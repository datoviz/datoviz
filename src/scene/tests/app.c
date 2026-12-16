/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene app tests */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#if defined(DVZ_HAS_GLFW) && DVZ_HAS_GLFW
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../app/_app.h"
#include "../../canvas/canvas_internal.h"
#include "../../drp2/_runtime.h"
#include "../../drp2/_stream.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "_technique.h"
#include "controller_internal.h"
#include "datoviz/app.h"
#include "datoviz/app_interop.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2.h"
#include "datoviz/ffi.h"
#include "datoviz/gui.h"
#include "datoviz/scene.h"
#include "datoviz/stream.h"
#include "../../vk/_gpu_ctx.h"
#include "datoviz/vk/device.h"
#include "datoviz/vk/gpu_ctx.h"
#include "datoviz/window.h"
#include "datoviz/window/backend.h"
#include "domain/field_internal.h"
#include "helpers.h"
#include "scientific.h"
#include "test_scene.h"
#include "sampled_plane_utils.h"
#include "testing.h"
#include "text/internal.h"
#include "text/text_internal.h"



/*************************************************************************************************/
/*  Macros                                                                                       */
/*************************************************************************************************/

#define TST_SCENE_APP_GPU_RES (TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN)

#define TST_SCENE_APP_GPU_FIXTURE "scene-app-gpu"

#define TST_SCENE_APP_CASE(test, resource_flags, isolation_mode)                                  \
    do                                                                                            \
    {                                                                                             \
        TstCaseDesc _tst_desc = tst_case_desc(#test, #test, (test));                              \
        _tst_desc.tags = tags;                                                                    \
        _tst_desc.resources = (resource_flags);                                                   \
        _tst_desc.isolation = (isolation_mode);                                                   \
        _tst_desc.fixture = ((resource_flags) & (TST_RES_GPU | TST_RES_VULKAN)) != 0              \
                                ? TST_SCENE_APP_GPU_FIXTURE                                       \
                                : NULL;                                                           \
        _tst_desc.fixture_scope = ((resource_flags) & (TST_RES_GPU | TST_RES_VULKAN)) != 0        \
                                      ? TST_FIXTURE_SCOPE_PROCESS                                 \
                                      : TST_FIXTURE_SCOPE_NONE;                                   \
        _tst_desc.run_flags = ((resource_flags) & (TST_RES_GPU | TST_RES_VULKAN)) != 0            \
                                  ? TST_RUN_CASE_ADAPTER_SUPPORTED                                \
                                  : TST_RUN_CASE_NONE;                                            \
        tst_suite_add_case((suite), _tst_desc);                                                   \
    } while (0)

#define TST_SCENE_APP_SHARED_CASE(test)                                                           \
    do                                                                                            \
    {                                                                                             \
        TstCaseDesc _tst_desc = tst_case_desc(#test, #test, (test));                              \
        _tst_desc.tags = tags;                                                                    \
        _tst_desc.resources = TST_SCENE_APP_GPU_RES;                                              \
        _tst_desc.isolation = TST_ISOLATION_SERIAL;                                               \
        _tst_desc.fixture = TST_SCENE_APP_GPU_FIXTURE;                                            \
        _tst_desc.fixture_scope = TST_FIXTURE_SCOPE_PROCESS;                                      \
        _tst_desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;                                     \
        _tst_desc.setup = _app_gpu_validation_setup;                                              \
        _tst_desc.teardown = _app_gpu_validation_teardown;                                        \
        tst_suite_add_case((suite), _tst_desc);                                                   \
    } while (0)

#define TST_SCENE_APP_EXEMPT_CASE(test, resource_flags, isolation_mode)                           \
    do                                                                                            \
    {                                                                                             \
        TstCaseDesc _tst_desc = tst_case_desc(#test, #test, (test));                              \
        _tst_desc.tags = tags;                                                                    \
        _tst_desc.resources = (resource_flags);                                                   \
        _tst_desc.isolation = (isolation_mode);                                                   \
        /* External GLFW surface setup owns its extension/configuration identity independently.   \
         */                                                                                       \
        _tst_desc.run_flags = TST_RUN_CASE_ADAPTER_EXEMPT;                                        \
        tst_suite_add_case((suite), _tst_desc);                                                   \
    } while (0)

#define TST_SCENE_APP_REQUIRE_VKLITE(ctx)                                                         \
    do                                                                                            \
    {                                                                                             \
        if (!_scene_vklite_runtime_available())                                                   \
        {                                                                                         \
            tst_skip((ctx), "Vulkan instance creation failed");                                   \
            return 0;                                                                             \
        }                                                                                         \
    } while (0)



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

/**
 * Apply a Phong material while preserving the current visual alpha mode.
 *
 * @param visual the visual
 * @param ambient ambient coefficient
 * @param diffuse diffuse coefficient
 * @param specular specular coefficient
 * @param shininess shininess exponent
 * @return 0 on success, -1 on error
 */
static int _test_set_phong_material(
    DvzVisual* visual, float ambient, float diffuse, float specular, float shininess)
{
    ANN(visual);
    DvzMaterialDesc material = dvz_phong_material_desc();
    material.alpha_mode = dvz_visual_alpha_mode(visual);
    material.phong.ambient = ambient;
    material.phong.diffuse = diffuse;
    material.phong.specular = specular;
    material.phong.shininess = shininess;
    return dvz_visual_set_material(visual, &material);
}



/**
 * Set the scene default ambient light intensity for lighting-independent render fixtures.
 *
 * @param scene the scene
 * @param intensity ambient light intensity
 * @return DVZ_OK on success, DVZ_ERROR on failure
 */
static DvzResult _test_set_ambient_intensity(DvzScene* scene, float intensity)
{
    ANN(scene);
    DvzLight* ambient = dvz_scene_default_ambient(scene);
    return ambient != NULL ? dvz_light_set_intensity(ambient, intensity) : DVZ_ERROR;
}



typedef struct
{
    uint32_t calls;
    double last_t;
    double last_dt;
    double total_dt;
} AppTimerProbe;


typedef struct
{
    uint32_t calls;
    DvzView* last_window;
} AppRequestFrameProbe;


typedef struct
{
    DvzScene* scene;
    DvzPanel* panel;
    DvzVisual* visual;
} AppAoQuad;


typedef struct
{
    uint32_t foreground_count;
    uint32_t background_count;
    uint32_t response_count;
    uint32_t dark_background_count;
    uint32_t max_delta;
    uint32_t changed_count;
} AppAoMetrics;


typedef struct
{
    uint8_t minimum;
    uint8_t p01;
    uint8_t p05;
    uint8_t median;
    double mean;
    uint32_t dark_count;
    uint32_t nongray_count;
} AppAoFrameMetrics;



/**
 * Return the temporary legacy descriptor used to exercise the semantic GTAO contract before R8.
 *
 * @param debug_view whether ambient visibility is presented explicitly
 * @return configured descriptor
 */
static DvzAoDesc _app_gtao_desc(bool debug_view)
{
    DvzAoDesc desc = dvz_ao_desc();
    desc.radius = 0.75f;
    desc.intensity = 2.0f;
    desc.thickness = 0.12f;
    desc.min_visibility = 0.15f;
    desc.quality = DVZ_AO_QUALITY_MEDIUM;
    desc.debug_mode = debug_view ? DVZ_AO_DEBUG_VISIBILITY : DVZ_AO_DEBUG_NONE;
    return desc;
}


typedef struct
{
    uint8_t rgb[3];
    bool skipped;
    const char* skip_reason;
} AppWboitCapture;


typedef struct
{
    uint8_t rgb[3];
    bool skipped;
    const char* skip_reason;
} AppSceneOcclusionCapture;


typedef struct
{
    uint32_t width;
    uint32_t height;
    uint64_t total_sum;
    uint64_t left_sum;
    uint64_t right_sum;
    bool skipped;
    const char* skip_reason;
} AppVolumeOcclusionCapture;


typedef struct
{
    uint32_t width;
    uint32_t height;
    uint8_t* rgba;
    bool skipped;
    const char* skip_reason;
} AppRgbaCapture;


typedef struct
{
    uint32_t error_count;
    bool sampled_bind_group_miss;
    bool contract_validation_failed;
} AppLogCapture;


typedef struct
{
    DvzGpuCtx* gpu_ctx;
    DvzDrp2Runtime* runtime;
    DvzWindowHost* window_host;
    uint32_t validation_errors_before;
    bool available;
    const char* skip_reason;
} DvzTestGpuFixture;



/**
 * Record the validation error count before a shared-fixture app test.
 *
 * @param suite active test context
 * @param item current test case
 * @return zero
 */
static int _app_gpu_validation_setup(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    DvzTestGpuFixture* fixture =
        (DvzTestGpuFixture*)tst_context_fixture(suite, TST_SCENE_APP_GPU_FIXTURE);
    if (fixture != NULL && fixture->available && fixture->gpu_ctx != NULL)
        fixture->validation_errors_before = dvz_gpu_ctx_error_count(fixture->gpu_ctx);
    return 0;
}



/**
 * Fail the responsible shared-fixture app test when it emitted a Vulkan validation error.
 *
 * @param suite active test context
 * @param item current test case
 * @return zero on a clean boundary, nonzero when validation reported a new error
 */
static int _app_gpu_validation_teardown(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    DvzTestGpuFixture* fixture =
        (DvzTestGpuFixture*)tst_context_fixture(suite, TST_SCENE_APP_GPU_FIXTURE);
    if (fixture == NULL || !fixture->available || fixture->gpu_ctx == NULL)
        return 0;

    DvzDevice* device = dvz_gpu_ctx_device(fixture->gpu_ctx);
    if (device != NULL)
        dvz_device_wait(device);
    uint32_t validation_errors_after = dvz_gpu_ctx_error_count(fixture->gpu_ctx);
    if (validation_errors_after != fixture->validation_errors_before)
    {
        log_error(
            "Vulkan validation errors increased during %s (%u -> %u)", item->name,
            fixture->validation_errors_before, validation_errors_after);
        return 1;
    }
    return 0;
}


typedef enum
{
    APP_VOLUME_OCCLUSION_MODE_DISABLED,
    APP_VOLUME_OCCLUSION_MODE_VOLUME,
    APP_VOLUME_OCCLUSION_MODE_SCENE,
} AppVolumeOcclusionMode;



/**
 * Return an app config that does not request extra instance extensions from borrowed GPU contexts.
 *
 * @return app config with GPU-extension requests disabled
 */
static DvzAppConfig _app_test_resource_config(void)
{
    DvzAppConfig config = dvz_app_config();
    config.instance_extension_count = 0;
    config.instance_extensions = NULL;
    config.enable_canvas_extensions = false;
    config.enable_glfw_extensions = false;
    return config;
}



/**
 * Create a GPU context with the same feature baseline as the default app path.
 *
 * @return GPU context, or NULL when Vulkan setup is unavailable
 */
static DvzGpuCtx* _app_test_gpu_ctx(const TstSuite* suite)
{
    DvzGpuCtxConfig gpu_cfg = dvz_testing_suite_gpu_ctx_config(suite);
    VkPhysicalDeviceFeatures features10 = {0};
    features10.independentBlend = true;
    dvz_gpu_ctx_config_features10(&gpu_cfg, &features10);
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    features12.timelineSemaphore = true;
    dvz_gpu_ctx_config_features12(&gpu_cfg, &features12);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    return _dvz_gpu_ctx_optional_sample_shading(&gpu_cfg);
}



/**
 * Create the process-scoped GPU fixture used by shared offscreen app tests.
 *
 * @param suite active test suite
 * @param worker_index scheduler worker index
 * @return fixture state
 */
static void* _app_gpu_fixture_create(TstSuite* suite, uint32_t worker_index)
{
    (void)suite;
    (void)worker_index;

    DvzTestGpuFixture* fixture = (DvzTestGpuFixture*)dvz_calloc(1, sizeof(DvzTestGpuFixture));
    ANN(fixture);

    fixture->window_host = dvz_window_host();
    if (fixture->window_host == NULL)
    {
        fixture->skip_reason = "window host creation failed";
        return fixture;
    }

    fixture->gpu_ctx = _app_test_gpu_ctx(suite);
    if (fixture->gpu_ctx == NULL)
    {
        fixture->skip_reason = "GPU context creation failed";
        return fixture;
    }

    DvzDrp2RuntimeConfig runtime_cfg = dvz_drp2_runtime_vklite_config(
        dvz_gpu_ctx_device(fixture->gpu_ctx), dvz_gpu_ctx_alloc(fixture->gpu_ctx));
    fixture->runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    if (fixture->runtime == NULL)
    {
        fixture->skip_reason = "DRP2 runtime creation failed";
        return fixture;
    }

    fixture->available = true;
    return fixture;
}



/**
 * Destroy a process-scoped GPU fixture used by shared offscreen app tests.
 *
 * @param fixture_ptr fixture state
 */
static void _app_gpu_fixture_destroy(void* fixture_ptr)
{
    DvzTestGpuFixture* fixture = (DvzTestGpuFixture*)fixture_ptr;
    if (fixture == NULL)
        return;
    if (fixture->gpu_ctx != NULL)
    {
        /* Other app paths may have loaded Volk against a later transient instance. */
        DvzInstance* instance = dvz_gpu_ctx_instance(fixture->gpu_ctx);
        if (instance != NULL && dvz_instance_handle(instance) != VK_NULL_HANDLE)
            volkLoadInstance(dvz_instance_handle(instance));
    }
    if (fixture->runtime != NULL)
    {
        dvz_drp2_runtime_destroy(fixture->runtime);
        fixture->runtime = NULL;
    }
    if (fixture->gpu_ctx != NULL)
    {
        dvz_gpu_ctx_destroy(fixture->gpu_ctx);
        fixture->gpu_ctx = NULL;
    }
    if (fixture->window_host != NULL)
    {
        dvz_window_host_destroy(fixture->window_host);
        fixture->window_host = NULL;
    }
    dvz_free(fixture);
}



/**
 * Create an app using the current test fixture when the case requested one.
 *
 * @param suite active test context
 * @param scene scene borrowed by the app
 * @return app, or NULL when setup is unavailable
 */
static DvzApp* _app_test_create(TstContext* suite, DvzScene* scene)
{
    ANN(suite);
    ANN(scene);

    DvzTestGpuFixture* fixture =
        (DvzTestGpuFixture*)tst_context_fixture(suite, TST_SCENE_APP_GPU_FIXTURE);
    if (fixture == NULL)
    {
        /* CPU-only callers intentionally retain the production app constructor. */
        return dvz_app(scene);
    }
    if (!fixture->available)
    {
        tst_skip(
            suite,
            fixture->skip_reason != NULL ? fixture->skip_reason : "GPU fixture unavailable");
        return NULL;
    }

    dvz_drp2_runtime_reset(fixture->runtime);
    DvzAppResources resources = dvz_app_resources();
    resources.gpu_ctx = fixture->gpu_ctx;
    resources.runtime = fixture->runtime;
    resources.window_host = fixture->window_host;
    DvzAppConfig config = _app_test_resource_config();
    DvzApp* app = dvz_app_with_resources(scene, &config, &resources);
    if (app == NULL)
    {
        tst_skip(suite, "app creation from shared GPU fixture failed");
    }
    return app;
}



/**
 * Create an app-owned runtime on the GPU selected by the current test fixture.
 *
 * @param suite active test context
 * @param scene scene borrowed by the app
 * @return app, or NULL when setup is unavailable
 */
static DvzApp* _app_test_create_owned_runtime(TstContext* suite, DvzScene* scene)
{
    ANN(suite);
    ANN(scene);

    DvzTestGpuFixture* fixture =
        (DvzTestGpuFixture*)tst_context_fixture(suite, TST_SCENE_APP_GPU_FIXTURE);
    if (fixture == NULL)
        return dvz_app(scene);
    if (!fixture->available)
    {
        tst_skip(
            suite,
            fixture->skip_reason != NULL ? fixture->skip_reason : "GPU fixture unavailable");
        return NULL;
    }

    DvzAppResources resources = dvz_app_resources();
    resources.gpu_ctx = fixture->gpu_ctx;
    resources.window_host = fixture->window_host;
    DvzAppConfig config = _app_test_resource_config();
    DvzApp* app = dvz_app_with_resources(scene, &config, &resources);
    if (app == NULL)
        tst_skip(suite, "app-owned runtime creation from shared GPU fixture failed");
    return app;
}



/**
 * Record one app-driven timer callback.
 *
 * @param animation animation handle
 * @param t current scene-clock time
 * @param dt elapsed scene-clock time
 * @param tick timer tick index
 * @param user_data timer probe storage
 */
static void _app_timer_probe_callback(
    DvzAnimation* animation, double t, double dt, uint64_t tick, void* user_data)
{
    (void)animation;
    (void)tick;
    AppTimerProbe* probe = (AppTimerProbe*)user_data;
    ANN(probe);
    probe->calls++;
    probe->last_t = t;
    probe->last_dt = dt;
    probe->total_dt += dt;
}


/**
 * Record one view request-frame callback.
 *
 * @param win view requesting a frame
 * @param user_data request-frame probe storage
 */
static void _app_request_frame_probe_callback(DvzView* win, void* user_data)
{
    AppRequestFrameProbe* probe = (AppRequestFrameProbe*)user_data;
    ANN(probe);
    probe->calls++;
    probe->last_window = win;
}


/**
 * Accept one view frame callback without mutating test state.
 *
 * @param win view that completed a frame
 * @param user_data unused callback user data
 */
static void _app_empty_frame_callback(DvzView* win, void* user_data)
{
    (void)win;
    (void)user_data;
}


/**
 * Summarize captured app draw errors during retained offscreen regression tests.
 *
 * @param suite the active test suite with log capture enabled
 * @param capture output log summary
 */
static void _app_log_capture_from_suite(TstContext* suite, AppLogCapture* capture)
{
    ANN(suite);
    ANN(capture);
    dvz_memset(capture, sizeof(AppLogCapture), 0, sizeof(AppLogCapture));
    uint32_t count = tst_log_capture_count(suite);
    for (uint32_t i = 0; i < count; i++)
    {
        const TstLogRecord* record = tst_log_capture_get(suite, i);
        if (record == NULL || record->level < LOG_ERROR)
            continue;
        capture->error_count++;
        capture->sampled_bind_group_miss =
            capture->sampled_bind_group_miss ||
            strstr(record->message, "DRP2 sampled bind group misses graph read resource") != NULL;
        capture->contract_validation_failed =
            capture->contract_validation_failed ||
            strstr(
                record->message, "emitted runtime DRP2 stream failed scene contract validation") !=
                NULL;
    }
}



/**
 * Add one indexed quad mesh to the panel used by ambient-visibility offscreen tests.
 *
 * @param scene scene owner
 * @param panel destination panel
 * @param xmin minimum X coordinate
 * @param xmax maximum X coordinate
 * @param ymin minimum Y coordinate
 * @param ymax maximum Y coordinate
 * @param z clip-depth-like scene coordinate
 * @param color per-vertex color
 * @return created quad handles
 */
static AppAoQuad _app_ao_add_quad(
    DvzScene* scene, DvzPanel* panel, float xmin, float xmax, float ymin, float ymax, float z,
    DvzColor color)
{
    ANN(scene);
    ANN(panel);

    AppAoQuad out = {.scene = scene, .panel = panel};
    out.visual = dvz_mesh(scene, 0);
    if (out.visual == NULL)
        return out;

    vec3 positions[4] = {
        {xmin, ymin, z},
        {xmax, ymin, z},
        {xmin, ymax, z},
        {xmax, ymax, z},
    };
    DvzColor colors[4] = {0};
    vec3 normals[4] = {
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
    };
    for (uint32_t i = 0; i < 4; i++)
        colors[i] = color;

    DvzIndex indices[6] = {0, 1, 2, 2, 1, 3};
    DvzSceneBuffer* index_buffer = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX,
                   .stride = sizeof(DvzIndex),
               });
    if (index_buffer == NULL)
        return out;
    if (dvz_scene_buffer_set_data(index_buffer, indices, sizeof(indices)) != DVZ_OK)
        return out;

    if (dvz_visual_set_data(out.visual, "position", positions, 4) != 0 ||
        dvz_visual_set_data(out.visual, "color", colors, 4) != 0 ||
        dvz_visual_set_data(out.visual, "normal", normals, 4) != 0 ||
        dvz_visual_set_buffer(out.visual, "index", index_buffer) != DVZ_OK ||
        dvz_panel_add_visual(panel, out.visual, NULL) != 0)
    {
        out.visual = NULL;
        return out;
    }
    return out;
}



/**
 * Add mesh and raycast-sphere geometry that exposes isolated, dense, and silhouette AO inputs.
 *
 * @param scene scene owner
 * @param panel destination panel
 * @return whether every visual was created and attached
 */
static bool _app_ao_add_test_geometry(DvzScene* scene, DvzPanel* panel)
{
    ANN(scene);
    ANN(panel);

    DvzColor back_color = {180, 190, 202, 255};
    AppAoQuad back =
        _app_ao_add_quad(scene, panel, -0.90f, +0.90f, -0.76f, +0.76f, -0.70f, back_color);
    if (back.visual == NULL)
        return false;

    DvzVisual* sphere = dvz_sphere(scene, DVZ_SPHERE_FLAGS_LIGHTING);
    if (sphere == NULL || dvz_sphere_set_mode(sphere, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) != DVZ_OK)
        return false;

    vec3 positions[5] = {
        {-0.48f, +0.12f, +0.02f}, {+0.12f, -0.10f, +0.04f}, {+0.30f, -0.04f, +0.06f},
        {+0.20f, +0.16f, +0.08f}, {+0.36f, +0.18f, +0.05f},
    };
    DvzColor colors[5] = {
        {230, 100, 82, 255}, {86, 195, 128, 255}, {88, 135, 230, 255},
        {235, 195, 78, 255}, {185, 95, 222, 255},
    };
    float radii[5] = {0.18f, 0.23f, 0.22f, 0.20f, 0.19f};
    return dvz_visual_set_data(sphere, "position", positions, 5) == DVZ_OK &&
           dvz_visual_set_data(sphere, "color", colors, 5) == DVZ_OK &&
           dvz_visual_set_data(sphere, "radius", radii, 5) == DVZ_OK &&
           dvz_panel_add_visual(panel, sphere, NULL) == DVZ_OK;
}



/**
 * Capture one app-rendered ambient-visibility frame.
 *
 * @param canvas source offscreen canvas
 * @param out_width output width
 * @param out_height output height
 * @param out_rgba output owned RGBA pixels
 * @return whether capture succeeded
 */
static bool
_app_ao_capture(DvzCanvas* canvas, uint32_t* out_width, uint32_t* out_height, uint8_t** out_rgba)
{
    ANN(canvas);
    ANN(out_width);
    ANN(out_height);
    ANN(out_rgba);
    *out_width = 0;
    *out_height = 0;
    *out_rgba = NULL;
    return dvz_canvas_capture_rgba(canvas, out_width, out_height, out_rgba) == DVZ_OK &&
           *out_rgba != NULL;
}



/**
 * Render a fixed number of offscreen frames for deterministic warmup.
 *
 * @param view offscreen view
 * @param frame_count number of frames
 * @return whether every frame completed
 */
static bool _app_ao_render_frames(DvzView* view, uint32_t frame_count)
{
    ANN(view);
    for (uint32_t i = 0; i < frame_count; i++)
    {
        if (dvz_view_render_once(view) != DVZ_CANVAS_FRAME_READY)
            return false;
    }
    return true;
}



/**
 * Measure global grayscale visibility distribution in one AO debug capture.
 *
 * @param rgba captured pixels
 * @param pixel_count number of pixels
 * @return visibility distribution metrics
 */
static AppAoFrameMetrics _app_ao_frame_metrics(const uint8_t* rgba, uint32_t pixel_count)
{
    ANN(rgba);
    ASSERT(pixel_count > 0);
    AppAoFrameMetrics out = {.minimum = UINT8_MAX};
    uint32_t histogram[256] = {0};
    uint64_t sum = 0;
    for (uint32_t i = 0; i < pixel_count; i++)
    {
        const uint8_t* pixel = &rgba[4 * i];
        uint8_t value = pixel[0];
        if (value < out.minimum)
            out.minimum = value;
        histogram[value]++;
        sum += value;
        if (value < 13)
            out.dark_count++;
        if (abs((int)pixel[0] - (int)pixel[1]) > 1 || abs((int)pixel[0] - (int)pixel[2]) > 1)
            out.nongray_count++;
    }
    out.mean = (double)sum / (double)pixel_count;

    uint32_t cumulative = 0;
    const uint32_t rank01 = (pixel_count + 99u) / 100u;
    const uint32_t rank05 = (pixel_count + 19u) / 20u;
    const uint32_t rank50 = (pixel_count + 1u) / 2u;
    bool has_p01 = false, has_p05 = false, has_median = false;
    for (uint32_t value = 0; value < 256; value++)
    {
        cumulative += histogram[value];
        if (!has_p01 && cumulative >= rank01)
        {
            out.p01 = (uint8_t)value;
            has_p01 = true;
        }
        if (!has_p05 && cumulative >= rank05)
        {
            out.p05 = (uint8_t)value;
            has_p05 = true;
        }
        if (!has_median && cumulative >= rank50)
        {
            out.median = (uint8_t)value;
            has_median = true;
        }
    }
    return out;
}



/** Return whether all four capture corners carry valid unoccluded debug visibility. */
static bool _app_ao_background_corners_valid(const uint8_t* rgba, uint32_t width, uint32_t height)
{
    ANN(rgba);
    if (width == 0 || height == 0)
        return false;
    const uint32_t indices[4] = {0, width - 1, (height - 1) * width, height * width - 1};
    for (uint32_t i = 0; i < 4; i++)
    {
        const uint8_t* pixel = &rgba[4 * indices[i]];
        if (pixel[0] < 254 || pixel[1] < 254 || pixel[2] < 254 ||
            abs((int)pixel[0] - (int)pixel[1]) > 1 || abs((int)pixel[0] - (int)pixel[2]) > 1)
            return false;
    }
    return true;
}



/**
 * Log one semantic GTAO debug metric record.
 *
 * @param label configuration label
 * @param rgba captured pixels
 * @param width capture width
 * @param height capture height
 * @param projection projection label
 * @param scale FOV or orthographic height
 * @param samples MSAA sample count
 */
static void _app_ao_log_frame_metrics(
    const char* label, const uint8_t* rgba, uint32_t width, uint32_t height,
    const char* projection, float scale, uint32_t samples)
{
    ANN(label);
    ANN(rgba);
    ANN(projection);
    AppAoFrameMetrics metrics = _app_ao_frame_metrics(rgba, width * height);
    log_info(
        "GTAO case=%s projection=%s scale=%.3f width=%u height=%u msaa=%u min=%u "
        "mean=%.3f p01=%u p05=%u p50=%u dark=%u nongray=%u",
        label, projection, scale, width, height, samples, metrics.minimum, metrics.mean,
        metrics.p01, metrics.p05, metrics.median, metrics.dark_count, metrics.nongray_count);
}



/**
 * Measure stable foreground, background, and AO response pixels for an RGBA capture pair.
 *
 * @param baseline non-AO RGBA pixels
 * @param ao AO RGBA pixels
 * @param image_width full capture width
 * @param x measured rectangle X origin
 * @param y measured rectangle Y origin
 * @param width capture width
 * @param height capture height
 * @return compact semantic metrics
 */
static AppAoMetrics _app_ao_region_metrics(
    const uint8_t* baseline, const uint8_t* ao, uint32_t image_width, uint32_t x, uint32_t y,
    uint32_t width, uint32_t height)
{
    ANN(baseline);
    ANN(ao);
    AppAoMetrics out = {0};
    const uint32_t clear_offset = 4 * (y * image_width + x);
    const uint8_t clear[3] = {
        baseline[clear_offset], baseline[clear_offset + 1], baseline[clear_offset + 2]};
    for (uint32_t row = 0; row < height; row++)
    {
        for (uint32_t column = 0; column < width; column++)
        {
            const uint32_t offset = 4 * ((y + row) * image_width + x + column);
            const uint8_t* a = &baseline[offset];
            const uint8_t* b = &ao[offset];
            uint32_t clear_delta = 0;
            for (uint32_t channel = 0; channel < 3; channel++)
                clear_delta += (uint32_t)abs((int)a[channel] - (int)clear[channel]);
            const bool strict_background = clear_delta <= 3;
            const bool strict_foreground = clear_delta >= 24;
            if (strict_foreground)
                out.foreground_count++;
            if (strict_background)
                out.background_count++;

            uint8_t visibility = b[0] < b[1] ? b[0] : b[1];
            visibility = visibility < b[2] ? visibility : b[2];
            if (strict_foreground && visibility < 254)
                out.response_count++;
            if (strict_background && visibility < 254)
                out.dark_background_count++;

            uint32_t pixel_delta = 0;
            for (uint32_t channel = 0; channel < 4; channel++)
            {
                uint32_t delta = (uint32_t)abs((int)a[channel] - (int)b[channel]);
                if (delta > pixel_delta)
                    pixel_delta = delta;
            }
            if (pixel_delta > 1)
                out.changed_count++;
            if (pixel_delta > out.max_delta)
                out.max_delta = pixel_delta;
        }
    }
    return out;
}



/** Measure stable foreground, background, and AO response over a full RGBA capture. */
static AppAoMetrics
_app_ao_metrics(const uint8_t* baseline, const uint8_t* ao, uint32_t width, uint32_t height)
{
    return _app_ao_region_metrics(baseline, ao, width, 0, 0, width, height);
}



/**
 * Measure a same-extent RGBA difference without assigning an image-quality expectation.
 *
 * @param a first RGBA pixels
 * @param b second RGBA pixels
 * @param pixel_count number of RGBA pixels
 * @return compact delta metrics
 */
static AppAoMetrics _app_ao_delta_metrics(const uint8_t* a, const uint8_t* b, uint32_t pixel_count)
{
    ANN(a);
    ANN(b);
    AppAoMetrics out = {0};
    for (uint32_t i = 0; i < pixel_count; i++)
    {
        uint32_t pixel_delta = 0;
        for (uint32_t channel = 0; channel < 4; channel++)
        {
            uint32_t delta = (uint32_t)abs((int)a[4 * i + channel] - (int)b[4 * i + channel]);
            if (delta > pixel_delta)
                pixel_delta = delta;
        }
        if (pixel_delta > 1)
            out.changed_count++;
        if (pixel_delta > out.max_delta)
            out.max_delta = pixel_delta;
    }
    return out;
}



/**
 * Measure a rectangular RGBA delta in a same-extent capture.
 *
 * @param a first RGBA pixels
 * @param b second RGBA pixels
 * @param width capture width
 * @param x rectangle X origin
 * @param y rectangle Y origin
 * @param rect_width rectangle width
 * @param rect_height rectangle height
 * @return compact rectangular delta metrics
 */
static AppAoMetrics _app_ao_region_delta_metrics(
    const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t x, uint32_t y,
    uint32_t rect_width, uint32_t rect_height)
{
    ANN(a);
    ANN(b);
    AppAoMetrics out = {0};
    for (uint32_t row = 0; row < rect_height; row++)
    {
        AppAoMetrics row_metrics = _app_ao_delta_metrics(
            &a[4 * ((y + row) * width + x)], &b[4 * ((y + row) * width + x)], rect_width);
        out.changed_count += row_metrics.changed_count;
        if (row_metrics.max_delta > out.max_delta)
            out.max_delta = row_metrics.max_delta;
    }
    return out;
}



/**
 * Measure the delta outside two panel rectangles.
 *
 * @param a first RGBA pixels
 * @param b second RGBA pixels
 * @param width capture width
 * @param height capture height
 * @param first first rectangle as X, Y, width, height
 * @param second second rectangle as X, Y, width, height
 * @return compact outside-region delta metrics
 */
static AppAoMetrics _app_ao_outside_delta_metrics(
    const uint8_t* a, const uint8_t* b, uint32_t width, uint32_t height, const uint32_t first[4],
    const uint32_t second[4])
{
    ANN(a);
    ANN(b);
    ANN(first);
    ANN(second);
    AppAoMetrics out = {0};
    for (uint32_t y = 0; y < height; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            bool in_first = x >= first[0] && x < first[0] + first[2] && y >= first[1] &&
                            y < first[1] + first[3];
            bool in_second = x >= second[0] && x < second[0] + second[2] && y >= second[1] &&
                             y < second[1] + second[3];
            if (in_first || in_second)
                continue;
            const uint8_t* pixel_a = &a[4 * (y * width + x)];
            const uint8_t* pixel_b = &b[4 * (y * width + x)];
            for (uint32_t channel = 0; channel < 4; channel++)
            {
                uint32_t delta = (uint32_t)abs((int)pixel_a[channel] - (int)pixel_b[channel]);
                if (delta > out.max_delta)
                    out.max_delta = delta;
                if (delta > 1)
                {
                    out.changed_count++;
                    break;
                }
            }
        }
    }
    return out;
}



/**
 * Add one full-panel transparent WBOIT primitive triangle.
 *
 * @param scene scene owner
 * @param panel destination panel
 * @param color per-vertex color
 * @return created visual, or NULL on failure
 */
static DvzVisual* _app_wboit_add_layer(DvzScene* scene, DvzPanel* panel, DvzColor color)
{
    ANN(scene);
    ANN(panel);
    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    if (visual == NULL)
        return NULL;

    vec3 positions[3] = {
        {-0.9f, -0.9f, 0.0f},
        {0.9f, -0.9f, 0.0f},
        {0.0f, 0.9f, 0.0f},
    };
    DvzColor colors[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
        colors[i] = color;

    if (dvz_visual_set_data(visual, "position", positions, 3) != 0 ||
        dvz_visual_set_data(visual, "color", colors, 3) != 0 ||
        dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_WBOIT) != 0 ||
        dvz_panel_add_visual(panel, visual, NULL) != 0)
    {
        return NULL;
    }
    return visual;
}



/**
 * Add one unlit primitive quad to a panel.
 *
 * @param scene scene owner
 * @param panel destination panel
 * @param xmin minimum X coordinate
 * @param xmax maximum X coordinate
 * @param ymin minimum Y coordinate
 * @param ymax maximum Y coordinate
 * @param z scene depth coordinate
 * @param color per-vertex color
 * @param alpha_mode alpha mode for the visual
 * @param depth_test whether the visual should depth-test
 * @return created visual, or NULL on failure
 */
static DvzVisual* _app_primitive_add_quad(
    DvzScene* scene, DvzPanel* panel, float xmin, float xmax, float ymin, float ymax, float z,
    DvzColor color, DvzAlphaMode alpha_mode, bool depth_test)
{
    ANN(scene);
    ANN(panel);

    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    if (visual == NULL)
        return NULL;

    vec3 positions[6] = {
        {xmin, ymin, z}, {xmax, ymin, z}, {xmin, ymax, z},
        {xmax, ymin, z}, {xmax, ymax, z}, {xmin, ymax, z},
    };
    DvzColor colors[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
        colors[i] = color;

    if (dvz_visual_set_data(visual, "position", positions, 6) != 0 ||
        dvz_visual_set_data(visual, "color", colors, 6) != 0 ||
        dvz_visual_set_alpha_mode(visual, alpha_mode) != 0 ||
        dvz_visual_set_depth_test(visual, depth_test) != 0 ||
        dvz_panel_add_visual(panel, visual, NULL) != 0)
    {
        return NULL;
    }
    return visual;
}



/**
 * Render one source-over scene-occlusion case and capture the center pixel.
 *
 * @param suite test context used for shared app resources
 * @param scene_occlusion_enabled whether scene occlusion should be enabled on the panel
 * @param occluder_hidden whether the occluder visual is hidden
 * @param occluder_alpha alpha channel used by the visible occluder
 * @return captured RGB values, or skipped=true when no app context is available
 */
static AppSceneOcclusionCapture _app_source_over_scene_occlusion_capture_center(
    TstContext* suite, bool scene_occlusion_enabled, bool occluder_hidden, uint8_t occluder_alpha)
{
    ANN(suite);
    AppSceneOcclusionCapture out = {0};
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return out;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    if (figure == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    if (panel == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor red = {240, 20, 20, 220};
    DvzColor green = {20, 220, 40, occluder_alpha};
    DvzVisual* occluded = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.6f, red, DVZ_ALPHA_BLENDED, true);
    DvzVisual* occluder = _app_primitive_add_quad(
        scene, panel, -0.45f, 0.45f, -0.45f, 0.45f, 0.2f, green, DVZ_ALPHA_BLENDED, true);
    if (occluded == NULL || occluder == NULL ||
        dvz_visual_set_scene_occluded(occluded, true) != 0 ||
        dvz_visual_set_scene_occluder(occluder, true) != 0)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    if (scene_occlusion_enabled && dvz_panel_set_scene_occlusion(
                                       panel, &(DvzSceneOcclusionDesc){
                                                  DVZ_STRUCT_INIT_FIELDS(DvzSceneOcclusionDesc),
                                                  .enabled = true,
                                                  .depth_bias = 0.0f,
                                                  .soft_edge = 0.001f,
                                                  .hidden_alpha = 0.05f,
                                              }) != 0)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    if (occluder_hidden)
        dvz_visual_set_visible(occluder, false);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_scene_destroy(scene);
        return out;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    if (win == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return out;
    }
    DvzCanvas* canvas = dvz_view_canvas(win);
    if (canvas == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return out;
    }

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        if (dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) != 0)
        {
            out.skipped = true;
            out.skip_reason = "app offscreen capture unavailable";
            dvz_app_destroy(app);
            dvz_scene_destroy(scene);
            return out;
        }
    }
    if (rgba != NULL && width == 64 && height == 64)
    {
        const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
        out.rgb[0] = center[0];
        out.rgb[1] = center[1];
        out.rgb[2] = center[2];
    }

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return out;
}



/**
 * Render two WBOIT layers and capture one pixel.
 *
 * @param suite test context used for shared app resources
 * @param reverse_order whether the blue layer is added before the red layer
 * @param panel_desc normalized panel rectangle
 * @param capture_x capture X coordinate
 * @param capture_y capture Y coordinate
 * @return captured RGB values, or skipped=true when no app context is available
 */
static AppWboitCapture _app_wboit_capture(
    TstContext* suite, bool reverse_order, DvzPanelDesc panel_desc, uint32_t capture_x,
    uint32_t capture_y)
{
    ANN(suite);
    AppWboitCapture out = {0};
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return out;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    if (figure == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    DvzPanel* panel = dvz_panel(figure, &panel_desc);
    if (panel == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor red = {255, 0, 0, 128};
    DvzColor blue = {0, 0, 255, 128};
    DvzVisual* first = reverse_order ? _app_wboit_add_layer(scene, panel, blue)
                                     : _app_wboit_add_layer(scene, panel, red);
    DvzVisual* second = reverse_order ? _app_wboit_add_layer(scene, panel, red)
                                      : _app_wboit_add_layer(scene, panel, blue);
    if (first == NULL || second == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_scene_destroy(scene);
        return out;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    if (win == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return out;
    }
    DvzCanvas* canvas = dvz_view_canvas(win);
    if (canvas == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return out;
    }

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        if (dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) != 0)
        {
            out.skipped = true;
            out.skip_reason = "app offscreen capture unavailable";
            dvz_app_destroy(app);
            dvz_scene_destroy(scene);
            return out;
        }
    }
    if (rgba != NULL && width == 64 && height == 64)
    {
        const uint8_t* center = _pixel_at(rgba, width, height, capture_x, capture_y);
        out.rgb[0] = center[0];
        out.rgb[1] = center[1];
        out.rgb[2] = center[2];
    }
    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return out;
}



/**
 * Sum the RGB luminance of a captured image.
 *
 * @param rgba captured RGBA8 buffer
 * @param pixel_count number of pixels
 * @return RGB luminance sum
 */
static uint64_t _app_rgb_sum(const uint8_t* rgba, uint32_t pixel_count)
{
    ANN(rgba);
    uint64_t sum = 0;
    for (uint32_t i = 0; i < pixel_count; i++)
    {
        const uint8_t* px = &rgba[4 * i];
        sum += (uint64_t)px[0] + (uint64_t)px[1] + (uint64_t)px[2];
    }
    return sum;
}


/**
 * Sum RGB luminance over one captured image region.
 *
 * @param rgba captured RGBA8 buffer
 * @param width captured image width
 * @param height captured image height
 * @param x0 inclusive region x origin
 * @param y0 inclusive region y origin
 * @param x1 exclusive region x end
 * @param y1 exclusive region y end
 * @return RGB luminance sum for the region
 */
static uint64_t _app_rgb_region_sum(
    const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t x0, uint32_t y0, uint32_t x1,
    uint32_t y1)
{
    ANN(rgba);
    if (x0 >= x1 || y0 >= y1 || x1 > width || y1 > height)
        return 0;

    uint64_t sum = 0;
    for (uint32_t y = y0; y < y1; y++)
    {
        for (uint32_t x = x0; x < x1; x++)
        {
            const uint8_t* px = _pixel_at(rgba, width, height, x, y);
            sum += (uint64_t)px[0] + (uint64_t)px[1] + (uint64_t)px[2];
        }
    }
    return sum;
}


/**
 * Sum one RGB channel over one captured image region.
 *
 * @param rgba captured RGBA8 buffer
 * @param width captured image width
 * @param height captured image height
 * @param x0 inclusive region x origin
 * @param y0 inclusive region y origin
 * @param x1 exclusive region x end
 * @param y1 exclusive region y end
 * @param channel RGB channel index
 * @return channel sum for the region
 */
static uint64_t _app_rgb_region_channel_sum(
    const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t x0, uint32_t y0, uint32_t x1,
    uint32_t y1, uint32_t channel)
{
    ANN(rgba);
    if (channel >= 3 || x0 >= x1 || y0 >= y1 || x1 > width || y1 > height)
        return 0;

    uint64_t sum = 0;
    for (uint32_t y = y0; y < y1; y++)
    {
        for (uint32_t x = x0; x < x1; x++)
        {
            const uint8_t* px = _pixel_at(rgba, width, height, x, y);
            sum += (uint64_t)px[channel];
        }
    }
    return sum;
}


/**
 * Count strongly yellow pixels in one captured image row interval.
 *
 * @param rgba captured RGBA8 buffer
 * @param width captured image width
 * @param height captured image height
 * @param y0 inclusive row origin
 * @param y1 exclusive row end
 * @return number of yellow-ish pixels in the interval
 */
static uint32_t _app_yellow_count_in_rows(
    const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t y0, uint32_t y1)
{
    ANN(rgba);
    if (y0 >= y1 || y1 > height)
        return 0;

    uint32_t count = 0;
    for (uint32_t y = y0; y < y1; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            const uint8_t* px = _pixel_at(rgba, width, height, x, y);
            if (px[0] > 70 && px[1] > 60 && px[2] < 70 && px[0] > px[2] + 35 && px[1] > px[2] + 25)
                count++;
        }
    }
    return count;
}


/**
 * Convert panel-pixel glyph bounds to a conservative pixel rectangle.
 *
 * @param visual the glyph visual
 * @param width capture width
 * @param height capture height
 * @param out_rect output x0, y0, x1, y1
 * @return whether bounds were resolved
 */
static bool _app_glyph_pixel_bounds(
    const DvzVisual* visual, uint32_t width, uint32_t height, uint32_t out_rect[4])
{
    ANN(visual);
    ANN(out_rect);
    DvzVisualDataView position_view = {0};
    if (dvz_visual_data(visual, "position", &position_view) != 0 ||
        position_view.item_size != 3 * sizeof(float))
    {
        return false;
    }

    const float* positions = position_view.data;
    const float* bounds = NULL;
    DvzVisualDataView bounds_view = {0};
    if (dvz_visual_data(visual, "bounds", &bounds_view) == 0 &&
        bounds_view.item_count == position_view.item_count &&
        bounds_view.item_size == 4 * sizeof(float))
    {
        bounds = bounds_view.data;
    }

    const float* angles = NULL;
    DvzVisualDataView angle_view = {0};
    if (dvz_visual_data(visual, "angle", &angle_view) == 0 &&
        angle_view.item_count == position_view.item_count && angle_view.item_size == sizeof(float))
    {
        angles = angle_view.data;
    }
    float min_x = +INFINITY;
    float min_y = +INFINITY;
    float max_x = -INFINITY;
    float max_y = -INFINITY;
    for (uint64_t i = 0; i < position_view.item_count; i++)
    {
        uint64_t pos_offset = 3 * i;
        float px = positions[pos_offset + 0];
        float py = positions[pos_offset + 1];
        if (bounds != NULL)
        {
            float c = angles != NULL ? cosf(angles[i]) : 1.0f;
            float s = angles != NULL ? sinf(angles[i]) : 0.0f;
            uint64_t bounds_offset = 4 * i;
            float x0 = bounds[bounds_offset + 0], y0 = bounds[bounds_offset + 1];
            float x1 = bounds[bounds_offset + 2], y1 = bounds[bounds_offset + 3];
            vec2 corners[4] = {{x0, y0}, {x0, y1}, {x1, y0}, {x1, y1}};
            for (uint32_t k = 0; k < 4; k++)
            {
                float x = px + c * corners[k][0] - s * corners[k][1];
                float y = py + s * corners[k][0] + c * corners[k][1];
                if (x < min_x)
                    min_x = x;
                if (x > max_x)
                    max_x = x;
                if (y < min_y)
                    min_y = y;
                if (y > max_y)
                    max_y = y;
            }
        }
        else
        {
            if (px < min_x)
                min_x = px;
            if (px > max_x)
                max_x = px;
            if (py < min_y)
                min_y = py;
            if (py > max_y)
                max_y = py;
        }
    }
    if (!isfinite(min_x) || !isfinite(min_y) || !isfinite(max_x) || !isfinite(max_y))
        return false;

    int x0 = (int)floorf(min_x);
    int y0 = (int)floorf(min_y);
    int x1 = (int)ceilf(max_x);
    int y1 = (int)ceilf(max_y);
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int)width)
        x1 = (int)width;
    if (y1 > (int)height)
        y1 = (int)height;
    if (x0 >= x1 || y0 >= y1)
        return false;
    out_rect[0] = (uint32_t)x0;
    out_rect[1] = (uint32_t)y0;
    out_rect[2] = (uint32_t)x1;
    out_rect[3] = (uint32_t)y1;
    return true;
}


/**
 * Return whether a captured pixel belongs to the green text foreground.
 *
 * @param pixel captured RGBA8 pixel
 * @return whether the pixel is a bright green foreground sample
 */
static bool _app_text_green_pixel(const uint8_t* pixel)
{
    ANN(pixel);
    return pixel[1] > 140 && pixel[0] < 100 && pixel[2] < 100;
}



/**
 * Render the deterministic EDL point fixture and return its captured RGBA pixels.
 *
 * @param suite test context used for shared app resources
 * @param enabled whether EDL should be enabled for the panel
 * @param near_clip camera near clipping distance
 * @param strength EDL strength when enabled
 * @return captured RGBA buffer, or skipped=true when no app context is available
 */
static AppRgbaCapture
_app_edl_point_capture(TstContext* suite, bool enabled, float near_clip, float strength)
{
    ANN(suite);
    AppRgbaCapture out = {0};
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return out;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    if (figure == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    if (panel == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }

    DvzCameraDesc camera = dvz_camera_desc();
    camera.projection.near_clip = near_clip;
    camera.projection.far_clip = 100.0f;
    if (dvz_panel_set_camera_desc(panel, &camera) != DVZ_OK)
    {
        dvz_scene_destroy(scene);
        return out;
    }

    DvzVisual* visual = dvz_point(scene, 0);
    if (visual == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    vec3 positions[6] = {
        {-0.24f, -0.18f, -0.30f}, {+0.18f, -0.12f, +0.10f}, {-0.05f, +0.18f, +0.36f},
        {+0.23f, +0.22f, -0.38f}, {-0.30f, +0.16f, +0.08f}, {+0.04f, -0.30f, +0.42f},
    };
    DvzColor colors[6] = {
        {255, 90, 80, 255},  {80, 220, 130, 255}, {80, 140, 255, 255},
        {240, 220, 80, 255}, {220, 80, 230, 255}, {80, 230, 230, 255},
    };
    float sizes[6] = {30.0f, 32.0f, 28.0f, 26.0f, 30.0f, 28.0f};
    if (dvz_visual_set_data(visual, "position", positions, 6) != 0 ||
        dvz_visual_set_data(visual, "color", colors, 6) != 0 ||
        dvz_visual_set_data(visual, "size", sizes, 6) != 0 ||
        dvz_panel_add_visual(panel, visual, NULL) != 0)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));
    DvzEdlDesc edl = {
        DVZ_STRUCT_INIT_FIELDS(DvzEdlDesc),
        .radius = 2.0f,
        .strength = strength,
        .depth_scale = 1.0f,
    };
    if (enabled && dvz_panel_set_edl(panel, &edl) != DVZ_OK)
    {
        dvz_scene_destroy(scene);
        return out;
    }

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_scene_destroy(scene);
        return out;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    if (win == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return out;
    }
    DvzCanvas* canvas = dvz_view_canvas(win);
    if (canvas == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return out;
    }

    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (out.rgba != NULL)
            dvz_free(out.rgba);
        out.rgba = NULL;
        out.width = 0;
        out.height = 0;
        if (dvz_canvas_capture_rgba(canvas, &out.width, &out.height, &out.rgba) != 0)
        {
            out.skipped = true;
            out.skip_reason = "app offscreen capture unavailable";
            dvz_app_destroy(app);
            dvz_scene_destroy(scene);
            return out;
        }
    }

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return out;
}


/**
 * Render a few app frames and return the last captured RGB luminance sum.
 *
 * @param app the offscreen app
 * @param canvas the view canvas
 * @param frame_count number of frames to render before returning
 * @param out_width captured width
 * @param out_height captured height
 * @param out_sum RGB luminance sum for the final frame
 * @return whether the capture succeeded
 */
static bool _app_capture_rgb_sum(
    DvzApp* app, DvzCanvas* canvas, uint32_t frame_count, uint32_t* out_width,
    uint32_t* out_height, uint64_t* out_sum)
{
    ANN(app);
    ANN(canvas);
    ANN(out_width);
    ANN(out_height);
    ANN(out_sum);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < frame_count; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        width = 0;
        height = 0;
        if (dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) != 0)
            return false;
        ANN(rgba);
    }

    *out_width = width;
    *out_height = height;
    *out_sum = _app_rgb_sum(rgba, width * height);
    dvz_free(rgba);
    return true;
}


/**
 * Create a minimal scene/figure/panel used by app timer integration tests.
 *
 * @param out_figure destination for the created figure handle
 * @return scene handle, or NULL on failure
 */
static DvzScene* _app_timer_test_scene(DvzFigure** out_figure)
{
    ANN(out_figure);
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return NULL;

    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    if (figure == NULL)
    {
        dvz_scene_destroy(scene);
        return NULL;
    }
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    if (panel == NULL)
    {
        dvz_scene_destroy(scene);
        return NULL;
    }
    (void)panel;

    *out_figure = figure;
    return scene;
}



int test_app_offscreen(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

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

    vec3 positions[3] = {{-0.5f, -0.5f, 0.0f}, {0.5f, -0.5f, 0.0f}, {0.0f, 0.5f, 0.0f}};
    DvzColor colors[3] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}};
    float sizes[3] = {10.0f, 20.0f, 15.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 3) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 3) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 3) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    /* Create app and offscreen window */
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    AT(dvz_app_vk_instance(app) != VK_NULL_HANDLE);
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    AppRequestFrameProbe request_probe = {0};
    AT(dvz_view_set_request_frame_callback(
           win, _app_request_frame_probe_callback, &request_probe) == DVZ_OK);
    AT(dvz_view_request_frame(win) == DVZ_OK);
    AT(request_probe.calls == 1);
    AT(request_probe.last_window == win);
    AT(dvz_view_emit_resize(win, 64, 64, 64, 64, 1.0f, 1.0f) == 0);
    AT(request_probe.calls == 2);
    AT(request_probe.last_window == win);

    /* Exercise host-driven and Datoviz-owned frame paths. */
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_app_render_once(app) == 0);
    dvz_app_run(app, 1);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_view_capabilities(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_view_capabilities skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }

    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    DvzCapabilitySnapshot caps = {0};
    AT(!dvz_view_capabilities(NULL, &caps));
    AT(!dvz_view_capabilities(win, NULL));
    AT(dvz_view_capabilities(win, &caps));
    AT(caps.struct_size == sizeof(DvzCapabilitySnapshot));
    AT(caps.max_buffer_size > 0);
    DvzDevice* device = dvz_stream_device(dvz_canvas_stream(dvz_view_canvas(win)));
    AT(device != NULL);
    VkPhysicalDevice physical_device = dvz_device_physical_device(device);
    AT(physical_device != VK_NULL_HANDLE);
    VkPhysicalDeviceProperties properties = {0};
    vkGetPhysicalDeviceProperties(physical_device, &properties);
    /* Native image validation must use this device's limit, not a portable fallback. */
    AT(caps.max_texture_dimension_2d == properties.limits.maxImageDimension2D);
    AT(caps.max_bind_groups ==
       DVZ_MIN(properties.limits.maxBoundDescriptorSets, DVZ_DRP2_MAX_BIND_GROUPS));
    AT(caps.max_vertex_buffers ==
       DVZ_MIN(properties.limits.maxVertexInputBindings, DVZ_SCENE_MAX_NODE_RESOURCES));
    AT(caps.max_color_attachments ==
       DVZ_MIN(properties.limits.maxColorAttachments, DVZ_DRP2_MAX_COLOR_ATTACHMENTS));
    AT(caps.max_texture_dimension_2d > 0);
    AT(caps.max_readback_size > 0);
    AT(caps.min_texture_copy_bytes_per_row_alignment > 0);
    AT(caps.shader_format_glsl);
    AT(caps.supports_readback);
    AT(!caps.query_profile_u32_r32 || caps.render_target_format_r32uint);
    AT(!caps.query_profile_u64_rg32 || caps.render_target_format_rg32uint);
    AT(!caps.query_profile_u64_2xr32 ||
       (caps.render_target_format_r32uint && caps.max_color_attachments >= 2));

    const uint64_t max_buffer_size = caps.max_buffer_size;
    caps.max_buffer_size = 0;
    DvzCapabilitySnapshot cached = {0};
    AT(dvz_view_capabilities(win, &cached));
    AT(cached.max_buffer_size == max_buffer_size);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_view_desc_offscreen_scale(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 80, 60, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_view_desc_offscreen_scale skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }

    DvzViewDesc desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
    desc.size_policy = DVZ_VIEW_SIZE_HOST_LOGICAL_PX;
    desc.size_width = 80;
    desc.size_height = 60;
    desc.device_scale = 2.0f;
    desc.user_scale = 1.5f;
    desc.render_scale = 1.25f;
    DvzView* win = dvz_view(app, figure, &desc);
    AT(win != NULL);

    uint32_t logical_width = 0;
    uint32_t logical_height = 0;
    uint32_t framebuffer_width = 0;
    uint32_t framebuffer_height = 0;
    dvz_view_logical_size(win, &logical_width, &logical_height);
    dvz_view_framebuffer_size(win, &framebuffer_width, &framebuffer_height);
    AT(logical_width == 80);
    AT(logical_height == 60);
    AT(framebuffer_width == 160);
    AT(framebuffer_height == 120);
    DvzExtent logical_size = dvz_view_size(win, DVZ_SIZE_LOGICAL);
    DvzExtent surface_size = dvz_view_size(win, DVZ_SIZE_SURFACE);
    DvzExtent render_size = dvz_view_size(win, DVZ_SIZE_RENDER);
    AT(logical_size.width == 80);
    AT(logical_size.height == 60);
    AT(surface_size.width == 160);
    AT(surface_size.height == 120);
    AT(render_size.width == 160);
    AT(render_size.height == 120);
    DvzScaleXY device_scale = dvz_view_device_scale_xy(win);
    AC(device_scale.x, 2.0f, 1e-6f);
    AC(device_scale.y, 2.0f, 1e-6f);
    AT(fabsf(dvz_view_device_scale(win) - 2.0f) < 1e-6f);
    AT(fabsf(dvz_view_user_scale(win) - 1.5f) < 1e-6f);
    AT(fabsf(dvz_view_render_scale(win) - 1.25f) < 1e-6f);

    uint32_t figure_width = 0;
    uint32_t figure_height = 0;
    dvz_figure_size(figure, &figure_width, &figure_height);
    AT(figure_width == 80);
    AT(figure_height == 60);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    uint32_t capture_width = 0;
    uint32_t capture_height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &capture_width, &capture_height, &rgba) == 0);
    AT(capture_width == 160);
    AT(capture_height == 120);
    dvz_free(rgba);

    AT(dvz_view_set_user_scale(win, 2.0f) == DVZ_OK);
    AT(fabsf(dvz_view_user_scale(win) - 2.0f) < 1e-6f);
    dvz_view_logical_size(win, &logical_width, &logical_height);
    dvz_view_framebuffer_size(win, &framebuffer_width, &framebuffer_height);
    AT(logical_width == 80);
    AT(logical_height == 60);
    AT(framebuffer_width == 160);
    AT(framebuffer_height == 120);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



int test_app_view_desc_offscreen_exact_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 0, 0, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_view_desc_offscreen_exact_pixels skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }

    DvzViewDesc desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
    desc.size_policy = DVZ_VIEW_SIZE_FRAMEBUFFER_PX;
    desc.size_width = 96;
    desc.size_height = 64;
    DvzView* win = dvz_view(app, figure, &desc);
    AT(win != NULL);

    uint32_t logical_width = 0;
    uint32_t logical_height = 0;
    uint32_t framebuffer_width = 0;
    uint32_t framebuffer_height = 0;
    dvz_view_logical_size(win, &logical_width, &logical_height);
    dvz_view_framebuffer_size(win, &framebuffer_width, &framebuffer_height);
    AT(logical_width == 96);
    AT(logical_height == 64);
    AT(framebuffer_width == 96);
    AT(framebuffer_height == 64);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



int test_app_offscreen_small_view_clamps_layout(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 320, 240, 0);
    AT(figure != NULL);

    DvzGrid* grid = dvz_figure_grid(figure, 1, 1);
    AT(grid != NULL);
    DvzPanel* panel = dvz_grid_panel(grid, 0, 0);
    AT(panel != NULL);
    AT(dvz_panel_set_reserve(
           panel,
           &(DvzPanelReserve){
               .left_px = 140.0f, .right_px = 80.0f, .bottom_px = 90.0f, .top_px = 45.0f}) ==
       DVZ_OK);

    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);
    vec3 positions[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor colors[1] = {{255, 255, 255, 255}};
    float sizes[1] = {16.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 1) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 1) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 1) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_small_view_clamps_layout skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }

    DvzViewDesc desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
    desc.size_policy = DVZ_VIEW_SIZE_HOST_LOGICAL_PX;
    desc.size_width = 120;
    desc.size_height = 90;
    DvzView* win = dvz_view(app, figure, &desc);
    AT(win != NULL);

    uint32_t logical_width = 0;
    uint32_t logical_height = 0;
    uint32_t framebuffer_width = 0;
    uint32_t framebuffer_height = 0;
    uint32_t figure_width = 0;
    uint32_t figure_height = 0;
    dvz_view_logical_size(win, &logical_width, &logical_height);
    dvz_view_framebuffer_size(win, &framebuffer_width, &framebuffer_height);
    dvz_figure_size(figure, &figure_width, &figure_height);
    AT(logical_width == 120);
    AT(logical_height == 90);
    AT(framebuffer_width == 120);
    AT(framebuffer_height == 90);
    AT(figure_width == 200);
    AT(figure_height == 200);

    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    uint32_t capture_width = 0;
    uint32_t capture_height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(win), &capture_width, &capture_height, &rgba) == 0);
    AT(capture_width == 120);
    AT(capture_height == 90);
    dvz_free(rgba);

    AT(dvz_view_resize(win, 80, 80) == 0);
    dvz_view_logical_size(win, &logical_width, &logical_height);
    dvz_view_framebuffer_size(win, &framebuffer_width, &framebuffer_height);
    dvz_figure_size(figure, &figure_width, &figure_height);
    AT(logical_width == 80);
    AT(logical_height == 80);
    AT(framebuffer_width == 80);
    AT(framebuffer_height == 80);
    AT(figure_width == 200);
    AT(figure_height == 200);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Keep a compact aligned chart at the requested logical size across resizes and device scales.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_app_offscreen_small_aligned_grid(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 640, 96, 0);
    AT(figure != NULL);
    DvzGrid* grid = dvz_figure_grid(figure, 2, 1);
    AT(grid != NULL);
    const DvzPanelReserve margins = {11, 11, 11, 11};
    AT(dvz_grid_set_margins(grid, &margins) == DVZ_OK);
    AT(dvz_grid_set_gutter(grid, 0, 4) == DVZ_OK);
    AT(dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES) == DVZ_OK);
    DvzPanel* rows[2] = {0};
    for (uint32_t i = 0; i < 2; i++)
    {
        rows[i] = dvz_grid_panel(grid, i, 0);
        AT(rows[i] != NULL);
        const DvzPanelReserve minimum = {
            .left_px = 117, .top_px = i == 0 ? 24 : 0, .bottom_px = i == 0 ? 0 : 4};
        AT(dvz_panel_set_min_reserve(rows[i], &minimum) == DVZ_OK);
        // Attach data so the title follows the first plot's edges.
        DvzVisual* point = dvz_point(scene, 0);
        AT(point != NULL);
        vec3 position = {0};
        DvzColor color = {0, 255, 0, 255};
        float size = 5.0f;
        AT(dvz_visual_set_data(point, "position", position, 1) == DVZ_OK);
        AT(dvz_visual_set_data(point, "color", &color, 1) == DVZ_OK);
        AT(dvz_visual_set_data(point, "size", &size, 1) == DVZ_OK);
        AT(dvz_panel_add_visual(rows[i], point, NULL) == DVZ_OK);
    }
    DvzPanelTitleDesc desc = dvz_panel_title_desc();
    desc.text = "Original and reversed colormaps";
    DvzPanelTitle* title = dvz_panel_title(rows[0], &desc);
    AT(title != NULL);
    DvzTextStyle style = dvz_text_style();
    style.size_px = 18.75f;
    style.color[0] = style.color[3] = 255;
    style.color[1] = style.color[2] = 0;
    AT(dvz_panel_title_set_style(title, &style) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 640, 96);
    AT(view != NULL);
    uint32_t width = 0, height = 0;
    const uint32_t heights[] = {96, 240, 96, 96};
    const uint32_t scales[] = {1, 1, 2, 1};
    for (uint32_t i = 0; i < 4; i++)
    {
        if (i != 0)
            AT(dvz_view_resize_scaled(view, 640, heights[i], (float)scales[i]) == DVZ_OK);
        dvz_figure_size(figure, &width, &height);
        AT(width == 640 && height == heights[i]);
        AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
        dvz_figure_size(figure, &width, &height);
        AT(width == 640 && height == heights[i]);
        DvzRect first = {0}, second = {0};
        AT(dvz_panel_plot_rect_px(rows[0], &first));
        AT(dvz_panel_plot_rect_px(rows[1], &second));
        AT(first.y >= 35 && first.height > 0);
        AC(first.height, second.height, 0.01f);
        AC(second.y - first.y - first.height, 4, 0.01f);
        AT((dvz_panel_layout_flags(rows[0]) & DVZ_PANEL_LAYOUT_BAND_COMPRESSED) == 0);

        // Only the title paints red. Its ink must clear the top clip and the first plot.
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(dvz_view_canvas(view), &width, &height, &rgba) == DVZ_OK);
        AT(width == 640 * scales[i] && height == heights[i] * scales[i]);
        uint32_t top = height, bottom = 0;
        for (uint32_t y = 0; y < height; y++)
        {
            for (uint32_t x = 0; x < width; x++)
            {
                const uint8_t* pixel = &rgba[4 * (y * width + x)];
                if (pixel[0] > pixel[1] + 60 && pixel[0] > pixel[2] + 60)
                {
                    if (top == height)
                        top = y;
                    bottom = y;
                    break;
                }
            }
        }
        dvz_free(rgba);
        AT(top < bottom && top > 11 * scales[i]);
        AT((float)bottom < first.y * (float)scales[i]);
    }

    // With an 8 px figure inset, only 62 px remain after the grid margins and gutter.
    // The fixed first row fits exactly, but the second row has no height.
    AT(dvz_figure_set_reserve(figure, &(DvzPanelReserve){.top_px = 8}) == DVZ_OK);
    AT(dvz_grid_set_row_size(grid, 0, DVZ_GRID_SIZE_FIXED_PX, 62) == DVZ_OK);
    AT(dvz_view_resize(view, 640, 96) == DVZ_OK);
    dvz_figure_size(figure, &width, &height);
    AT(width == 640 && height == 200);
    AT(dvz_grid_set_row_size(grid, 0, DVZ_GRID_SIZE_WEIGHT, 1) == DVZ_OK);
    AT(dvz_view_resize(view, 640, 96) == DVZ_OK);
    dvz_figure_size(figure, &width, &height);
    AT(width == 640 && height == 96);

    // One unaligned grid requires the old minimum. A destroyed grid slot must not retain it.
    DvzGrid* other = dvz_figure_grid(figure, 1, 1);
    AT(other != NULL);
    AT(dvz_grid_panel(other, 0, 0) != NULL);
    AT(dvz_view_resize(view, 640, 96) == DVZ_OK);
    dvz_figure_size(figure, &width, &height);
    AT(width == 640 && height == 200);
    dvz_grid_destroy(other);
    AT(dvz_view_resize(view, 180, 96) == DVZ_OK);
    dvz_figure_size(figure, &width, &height);
    AT(width == 180 && height == 96);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure on-demand scheduling sees retained scene mutations without an explicit frame request.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_scheduler_sees_scene_dirty_without_request(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    AT(panel != NULL);

    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);
    vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor color[1] = {{255, 255, 255, 255}};
    float size[1] = {8.0f};
    AT(dvz_visual_set_data(visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(visual, "color", color, 1) == 0);
    AT(dvz_visual_set_data(visual, "size", size, 1) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_scheduler_sees_scene_dirty_without_request skipped: GPU context "
            "failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    AT(_dvz_view_scheduler_should_render(win, 0));
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    if (_dvz_view_scheduler_should_render(win, 0))
        AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(!_dvz_view_scheduler_should_render(win, 0));

    AppRequestFrameProbe request_probe = {0};
    AT(dvz_view_set_request_frame_callback(
           win, _app_request_frame_probe_callback, &request_probe) == DVZ_OK);

    float updated_size[1] = {16.0f};
    AT(dvz_visual_set_data(visual, "size", updated_size, 1) == 0);
    AT(request_probe.calls == 1);
    AT(request_probe.last_window == win);
    AT(_dvz_view_scheduler_should_render(win, 0));
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(!_dvz_view_scheduler_should_render(win, 0));

    dvz_visual_set_visible(visual, false);
    AT(request_probe.calls == 2);
    AT(request_probe.last_window == win);
    AT(_dvz_view_scheduler_should_render(win, 0));
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(!_dvz_view_scheduler_should_render(win, 0));

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure on-demand app runs treat frame callbacks as continuous work.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_frame_callback_enables_continuous_scheduler(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_frame_callback_enables_continuous_scheduler skipped: GPU context "
            "failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }

    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    AT(!_dvz_app_has_continuous_work(app));
    AT(!_dvz_view_has_continuous_work(win));
    AT(dvz_view_set_frame_callback(win, _app_empty_frame_callback, NULL) == DVZ_OK);
    AT(_dvz_app_has_continuous_work(app));
    AT(_dvz_view_has_continuous_work(win));
    AT(dvz_view_set_frame_callback(win, NULL, NULL) == DVZ_OK);
    AT(!_dvz_app_has_continuous_work(app));
    AT(!_dvz_view_has_continuous_work(win));

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Keep active rendering progressing while another view retains its last submitted canvas frame.
 *
 * @param suite active test context
 * @param item active test descriptor
 * @return zero on success
 */
int test_app_offscreen_paused_view_does_not_exhaust_frames(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figures[2] = {0};
    for (uint32_t i = 0; i < 2; i++)
    {
        figures[i] = dvz_figure(scene, 64, 64, 0);
        ANN(figures[i]);
        ANN(dvz_panel_full(figures[i]));
    }
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* paused = dvz_view_offscreen(app, figures[0], 64, 64);
    DvzView* active = dvz_view_offscreen(app, figures[1], 64, 64);
    ANN(paused);
    ANN(active);
    AT(dvz_view_render_once(paused) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_serial(paused) == 1);
    for (uint32_t i = 0; i < 130; i++)
    {
        dvz_view_request_frame(active);
        AT(dvz_view_render_once(active) == DVZ_CANVAS_FRAME_READY);
        AT(dvz_view_render_serial(active) == i + 1);
        AT(dvz_view_render_serial(paused) == 1);
    }
    // The inactive view can resume after the active view has crossed the bounded token window.
    dvz_view_request_frame(paused);
    AT(dvz_view_render_once(paused) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_serial(paused) == 2);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure interaction demand schedules only the view that owns the active figure.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_interaction_demand_is_view_scoped(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure0 = dvz_figure(scene, 64, 64, 0);
    DvzFigure* figure1 = dvz_figure(scene, 64, 64, 0);
    AT(figure0 != NULL);
    AT(figure1 != NULL);
    DvzPanel* panel0 = dvz_panel_full(figure0);
    DvzPanel* panel1 = dvz_panel_full(figure1);
    AT(panel0 != NULL);
    AT(panel1 != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_interaction_demand_is_view_scoped skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win0 = dvz_view_offscreen(app, figure0, 64, 64);
    DvzView* win1 = dvz_view_offscreen(app, figure1, 64, 64);
    AT(win0 != NULL);
    AT(win1 != NULL);
    DvzPanzoom* panzoom0 = dvz_view_panzoom(win0, panel0, NULL);
    AT(panzoom0 != NULL);

    AT(dvz_view_render_once(win0) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_once(win1) == DVZ_CANVAS_FRAME_READY);
    if (_dvz_view_scheduler_should_render(win0, 0))
        AT(dvz_view_render_once(win0) == DVZ_CANVAS_FRAME_READY);
    if (_dvz_view_scheduler_should_render(win1, 0))
        AT(dvz_view_render_once(win1) == DVZ_CANVAS_FRAME_READY);
    AT(!_dvz_view_scheduler_should_render(win1, 0));
    AT(!_dvz_app_has_continuous_work(app));

    panzoom0->interacting = true;
    AT(_dvz_app_has_continuous_work(app));
    AT(_dvz_view_has_continuous_work(win0));
    AT(!_dvz_view_has_continuous_work(win1));
    AT(_dvz_view_scheduler_should_render(win0, 0));
    AT(!_dvz_view_scheduler_should_render(win1, 0));

    panzoom0->interacting = false;
    AT(!_dvz_app_has_continuous_work(app));
    AT(!_dvz_view_has_continuous_work(win0));

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure query requests notify hosted view repaint callbacks.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_query_requests_notify_hosted_callback(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    AT(panel != NULL);

    DvzVisual* points = dvz_point(scene, 0);
    AT(points != NULL);
    dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 point_pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor point_color[1] = {{255, 255, 0, 255}};
    float point_size[1] = {24.0f};
    AT(dvz_visual_set_data(points, "position", point_pos, 1) == 0);
    AT(dvz_visual_set_data(points, "color", point_color, 1) == 0);
    AT(dvz_visual_set_data(points, "size", point_size, 1) == 0);
    AT(dvz_panel_add_visual(panel, points, NULL) == 0);

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_PIXEL);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4] = {0};
    for (uint32_t i = 0; i < 16; i++)
    {
        pixels[4 * i + 0] = 255;
        pixels[4 * i + 3] = 255;
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(
           panel, image,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = -1}) ==
       0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_query_requests_notify_hosted_callback skipped: GPU context "
                 "failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    if (_dvz_view_scheduler_should_render(win, 0))
        AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(!_dvz_view_scheduler_should_render(win, 0));

    AppRequestFrameProbe request_probe = {0};
    dvz_view_set_request_frame_callback(win, _app_request_frame_probe_callback, &request_probe);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 1}) == 0);
    AT(request_probe.calls == 1);
    AT(request_probe.last_window == win);
    AT(_dvz_view_scheduler_should_render(win, 0));

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 2}) == 0);
    AT(request_probe.calls == 2);
    AT(request_probe.last_window == win);
    AT(_dvz_view_scheduler_should_render(win, 0));

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure multiple apps sharing one scene receive independent request-frame notifications.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_shared_scene_request_frame_subscribers(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    AT(panel != NULL);

    DvzApp* app1 = _app_test_create(suite, scene);
    if (app1 == NULL)
    {
        log_warn("test_app_offscreen_shared_scene_request_frame_subscribers skipped: GPU context "
                 "failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win1 = dvz_view_offscreen(app1, figure, 64, 64);
    AT(win1 != NULL);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceFeatures features10 = {0};
    features10.independentBlend = true;
    dvz_gpu_ctx_config_features10(&gpu_cfg, &features10);
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    features12.timelineSemaphore = true;
    dvz_gpu_ctx_config_features12(&gpu_cfg, &features12);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* gpu_ctx2 = dvz_gpu_ctx(&gpu_cfg);
    if (gpu_ctx2 == NULL)
    {
        tst_skip(suite, "second GPU context failed");
        dvz_app_destroy(app1);
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzAppResources resources2 = dvz_app_resources();
    resources2.gpu_ctx = gpu_ctx2;
    DvzAppConfig config2 = _app_test_resource_config();
    DvzApp* app2 = dvz_app_with_resources(scene, &config2, &resources2);
    if (app2 == NULL)
    {
        log_warn("test_app_offscreen_shared_scene_request_frame_subscribers skipped: second GPU "
                 "context failed");
        tst_skip(suite, "second GPU context failed");
        dvz_app_destroy(app1);
        dvz_gpu_ctx_destroy(gpu_ctx2);
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win2 = dvz_view_offscreen(app2, figure, 64, 64);
    AT(win2 != NULL);

    AppRequestFrameProbe probe1 = {0};
    AppRequestFrameProbe probe2 = {0};
    dvz_view_set_request_frame_callback(win1, _app_request_frame_probe_callback, &probe1);
    dvz_view_set_request_frame_callback(win2, _app_request_frame_probe_callback, &probe2);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 1}) == 0);
    AT(probe1.calls == 1);
    AT(probe1.last_window == win1);
    AT(probe2.calls == 1);
    AT(probe2.last_window == win2);

    dvz_app_destroy(app1);
    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 2}) == 0);
    AT(probe1.calls == 1);
    AT(probe2.calls == 2);
    AT(probe2.last_window == win2);

    dvz_app_destroy(app2);
    dvz_gpu_ctx_destroy(gpu_ctx2);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure a retained scene renders on the first frame after replacing its app/runtime boundary.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_reopen_same_scene_first_frame(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, (DvzColor){32, 160, 224, 255});

    uint64_t sums[2] = {0};
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        DvzApp* app = _app_test_create_owned_runtime(suite, scene);
        if (app == NULL)
        {
            log_warn(
                "test_app_offscreen_reopen_same_scene_first_frame skipped: app creation failed");
            tst_skip(suite, "app creation failed");
            dvz_scene_destroy(scene);
            return 0;
        }
        DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
        AT(win != NULL);
        DvzCanvas* canvas = dvz_view_canvas(win);
        AT(canvas != NULL);

        AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        AT(width == 64 && height == 64);
        sums[pass] = _app_rgb_sum(rgba, width * height);
        dvz_free(rgba);
        dvz_app_destroy(app);
    }

    AT(sums[0] > 0);
    AT(sums[1] == sums[0]);

    dvz_scene_destroy(scene);
    return 0;
}



int test_app_offscreen_timer_advances_in_app_run(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzFigure* figure = NULL;
    DvzScene* scene = _app_timer_test_scene(&figure);
    AT(scene != NULL);
    ANN(figure);

    dvz_scene_set_clock_mode(scene, DVZ_SCENE_CLOCK_FIXED_STEP);
    dvz_scene_set_fps(scene, 4.0);
    AppTimerProbe probe = {0};
    DvzAnimTimerDesc timer_desc = dvz_anim_timer_desc();
    timer_desc.callback = _app_timer_probe_callback;
    timer_desc.user_data = &probe;
    DvzAnimation* timer = dvz_anim_timer(scene, &timer_desc);
    ANN(timer);
    dvz_anim_start(timer, 0.0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_timer_advances_in_app_run skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    dvz_app_run(app, 2);

    AT(probe.calls == 2);
    AC(probe.last_t, 0.25, EPS);
    AC(probe.last_dt, 0.25, EPS);
    AC(probe.total_dt, 0.25, EPS);
    AC(dvz_scene_clock_time(scene), 0.25, EPS);
    AC(dvz_scene_clock_dt(scene), 0.25, EPS);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_timer_advances_in_render_once(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzFigure* figure = NULL;
    DvzScene* scene = _app_timer_test_scene(&figure);
    AT(scene != NULL);
    ANN(figure);

    dvz_scene_set_clock_mode(scene, DVZ_SCENE_CLOCK_FIXED_STEP);
    dvz_scene_set_fps(scene, 8.0);
    AppTimerProbe probe = {0};
    DvzAnimTimerDesc timer_desc = dvz_anim_timer_desc();
    timer_desc.callback = _app_timer_probe_callback;
    timer_desc.user_data = &probe;
    DvzAnimation* timer = dvz_anim_timer(scene, &timer_desc);
    ANN(timer);
    dvz_anim_start(timer, 0.0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_timer_advances_in_render_once skipped: GPU context creation "
                 "failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    AppRequestFrameProbe request_probe = {0};
    dvz_view_set_request_frame_callback(win, _app_request_frame_probe_callback, &request_probe);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(request_probe.calls >= 1);
    AT(request_probe.last_window == win);
    uint32_t calls_after_first_frame = request_probe.calls;
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(request_probe.calls > calls_after_first_frame);
    AT(request_probe.last_window == win);

    AT(probe.calls == 2);
    AC(probe.last_t, 0.125, EPS);
    AC(probe.last_dt, 0.125, EPS);
    AC(probe.total_dt, 0.125, EPS);
    AC(dvz_scene_clock_time(scene), 0.125, EPS);
    AC(dvz_scene_clock_dt(scene), 0.125, EPS);

    dvz_anim_stop(timer);
    uint32_t calls_after_active_frames = request_probe.calls;
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(request_probe.calls == calls_after_active_frames);
    AT(!dvz_scene_has_active_animations(scene));

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_render_enabled_gate(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzFigure* figure = NULL;
    DvzScene* scene = _app_timer_test_scene(&figure);
    AT(scene != NULL);
    ANN(figure);

    dvz_scene_set_clock_mode(scene, DVZ_SCENE_CLOCK_FIXED_STEP);
    dvz_scene_set_fps(scene, 8.0);
    AppTimerProbe timer_probe = {0};
    DvzAnimTimerDesc timer_desc = dvz_anim_timer_desc();
    timer_desc.callback = _app_timer_probe_callback;
    timer_desc.user_data = &timer_probe;
    DvzAnimation* timer = dvz_anim_timer(scene, &timer_desc);
    ANN(timer);
    dvz_anim_start(timer, 0.0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_render_enabled_gate skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    AT(dvz_view_render_enabled(win));

    AppRequestFrameProbe request_probe = {0};
    AT(dvz_view_set_request_frame_callback(
           win, _app_request_frame_probe_callback, &request_probe) == DVZ_OK);

    AT(dvz_view_set_render_enabled(win, false) == DVZ_OK);
    AT(!dvz_view_render_enabled(win));
    AT(dvz_view_render_once(win) == 0);
    AT(request_probe.calls == 0);
    AT(timer_probe.calls == 0);
    AC(dvz_scene_clock_time(scene), 0.0, EPS);

    AT(dvz_view_set_render_enabled(win, true) == DVZ_OK);
    AT(dvz_view_render_enabled(win));
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(request_probe.calls >= 1);
    AT(request_probe.last_window == win);
    AT(timer_probe.calls == 1);
    AC(dvz_scene_clock_time(scene), 0.0, EPS);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_draw_failure_retries(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzFigure* figure = NULL;
    DvzScene* scene = _app_timer_test_scene(&figure);
    AT(scene != NULL);
    ANN(figure);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    AppRequestFrameProbe request_probe = {0};
    AT(dvz_view_set_request_frame_callback(
           win, _app_request_frame_probe_callback, &request_probe) == DVZ_OK);

    _dvz_view_test_force_draw_failure(win, true);
    tst_expect_error_begin(suite);
    AT(dvz_view_render_once(win) < 0);
    AT(tst_expect_error_end(suite) == 0);
    AT(request_probe.calls == 0);
    AT(_dvz_view_scheduler_should_render(win, UINT64_MAX));

    _dvz_view_test_force_draw_failure(win, false);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_view_panel_panzoom_helper(TstContext* suite, const TstCase* item)
{
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_view_panel_panzoom_helper skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }

    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);

    DvzPanzoom* panzoom = dvz_view_panzoom(win, panel, NULL);
    ANN(panzoom);

    DvzController* controller_x = dvz_panel_controller(panel, DVZ_DIM_X);
    DvzController* controller_y = dvz_panel_controller(panel, DVZ_DIM_Y);
    DvzController* controller_z = dvz_panel_controller(panel, DVZ_DIM_Z);
    AT(controller_x != NULL);
    AT(controller_x == controller_y);
    AT(controller_z == NULL);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_view_connects_prebound_panel_controller(TstContext* suite, const TstCase* item)
{
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzController* controller = dvz_panzoom(scene, NULL);
    ANN(controller);
    DvzPanzoom* panzoom = dvz_controller_panzoom(controller);
    ANN(panzoom);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
    AC(panzoom->zoom[0], 1.0f, EPS);
    AC(panzoom->zoom[1], 1.0f, EPS);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_view_connects_prebound_panel_controller skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }

    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);

    AT(dvz_view_emit_wheel(win, 32.0f, 32.0f, 64.0f, 64.0f, 0.0f, 1.0f, 0) == 0);
    AT(panzoom->zoom[0] > 1.0f);
    AT(panzoom->zoom[1] > 1.0f);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



#if defined(DVZ_HAS_GLFW) && DVZ_HAS_GLFW
int test_app_external_surface_release_waits(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    tst_expect_error_begin(suite);
    const bool glfw_initialized = dvz_window_glfw_init();
    (void)tst_expect_error_end(suite);
    if (!glfw_initialized)
    {
        log_warn("test_app_external_surface_release_waits skipped: GLFW could not initialize");
        tst_skip(suite, "GLFW could not initialize");
        return 0;
    }

    uint32_t extension_count = 0;
    const char** extensions = glfwGetRequiredInstanceExtensions(&extension_count);
    if (extension_count == 0 || extensions == NULL)
    {
        log_warn(
            "test_app_external_surface_release_waits skipped: GLFW returned no Vulkan extensions");
        tst_skip(suite, "GLFW returned no Vulkan extensions");
        return 0;
    }

    DvzFigure* figure = NULL;
    DvzScene* scene = _app_timer_test_scene(&figure);
    AT(scene != NULL);
    ANN(figure);

    DvzAppConfig app_cfg = dvz_app_config();
    app_cfg.instance_extension_count = extension_count;
    app_cfg.instance_extensions = extensions;
    app_cfg.enable_canvas_extensions = true;
    app_cfg.enable_glfw_extensions = false;
    app_cfg.present_mode = DVZ_APP_PRESENT_MODE_MAILBOX;
    DvzApp* app = dvz_app_with_config(scene, &app_cfg);
    if (app == NULL)
    {
        log_warn("test_app_external_surface_release_waits skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }

    VkInstance instance = dvz_app_vk_instance(app);
    AT(instance != VK_NULL_HANDLE);

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    GLFWwindow* glfw_window =
        glfwCreateWindow(64, 64, "test_app_external_surface_release_waits", NULL, NULL);
    if (glfw_window == NULL)
    {
        log_warn("test_app_external_surface_release_waits skipped: GLFW window creation failed");
        tst_skip(suite, "GLFW window creation failed");
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return 0;
    }

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkResult surface_res = glfwCreateWindowSurface(instance, glfw_window, NULL, &surface);
    if (surface_res != VK_SUCCESS || surface == VK_NULL_HANDLE)
    {
        log_warn(
            "test_app_external_surface_release_waits skipped: surface creation failed (%d)",
            (int)surface_res);
        tst_skip(suite, "Vulkan surface creation failed");
        glfwDestroyWindow(glfw_window);
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return 0;
    }

    const char* old_present_mode = getenv("DVZ_PRESENT_MODE");
    char saved_present_mode[64] = {0};
    if (old_present_mode != NULL)
        dvz_snprintf(saved_present_mode, sizeof(saved_present_mode), "%s", old_present_mode);
    AT(tst_setenv("DVZ_PRESENT_MODE", "fifo") == 0);
    DvzView* win = dvz_ffi_view_external_surface(
        app, figure, (void*)instance, (uint64_t)(uintptr_t)surface, 64, 64, 1.0f, 1.0f, false);
    if (old_present_mode != NULL)
        (void)tst_setenv("DVZ_PRESENT_MODE", saved_present_mode);
    else
        (void)tst_unsetenv("DVZ_PRESENT_MODE");
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    AT(canvas->cfg.present_mode == VK_PRESENT_MODE_FIFO_KHR);
    AT((canvas->cfg.flags & DVZ_CANVAS_CONFIG_PRESENT_MODE_EXPLICIT) != 0);

    AppRequestFrameProbe request_probe = {0};
    dvz_view_set_request_frame_callback(win, _app_request_frame_probe_callback, &request_probe);
    AT(dvz_ffi_view_update_external_surface(
           win, (void*)instance, (uint64_t)(uintptr_t)surface, 64, 64, 1.0f, 1.0f, false) == 0);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

    AT(dvz_view_release_external_surface(win) == DVZ_CANVAS_FRAME_WAIT_SURFACE);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_WAIT_SURFACE);
    AT(dvz_app_render_once(app) == DVZ_CANVAS_FRAME_WAIT_SURFACE);

    vkDestroySurfaceKHR(instance, surface, NULL);
    glfwDestroyWindow(glfw_window);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}
#endif


int test_app_offscreen_panel_three_visuals_all_drawn(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    AT(panel != NULL);

    /* Three non-overlapping points: red (left), green (center), blue (right). */
    float pos_r[3] = {-0.6f, 0.0f, 0.0f};
    float pos_g[3] = {0.0f, 0.0f, 0.0f};
    float pos_b[3] = {0.6f, 0.0f, 0.0f};
    DvzColor red = {220, 20, 20, 255};
    DvzColor green = {20, 220, 20, 255};
    DvzColor blue = {20, 20, 220, 255};
    float size = 10.0f;

    DvzVisual* vr = dvz_point(scene, 0);
    DvzVisual* vg = dvz_point(scene, 0);
    DvzVisual* vb = dvz_point(scene, 0);
    AT(dvz_visual_set_data(vr, "position", pos_r, 1) == 0);
    AT(dvz_visual_set_data(vr, "color", &red, 1) == 0);
    AT(dvz_visual_set_data(vr, "size", &size, 1) == 0);
    AT(dvz_visual_set_data(vg, "position", pos_g, 1) == 0);
    AT(dvz_visual_set_data(vg, "color", &green, 1) == 0);
    AT(dvz_visual_set_data(vg, "size", &size, 1) == 0);
    AT(dvz_visual_set_data(vb, "position", pos_b, 1) == 0);
    AT(dvz_visual_set_data(vb, "color", &blue, 1) == 0);
    AT(dvz_visual_set_data(vb, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, vr, NULL) == 0);
    AT(dvz_panel_add_visual(panel, vg, NULL) == 0);
    AT(dvz_panel_add_visual(panel, vb, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_panel_three_visuals_all_drawn skipped: GPU context creation "
                 "failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t red_count = 0, green_count = 0, blue_count = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);

        red_count = green_count = blue_count = 0;
        for (uint32_t i = 0; i < width * height; i++)
        {
            uint8_t* px = &rgba[4 * i];
            if (px[0] > 150 && px[0] > px[1] + 80 && px[0] > px[2] + 80)
                red_count++;
            if (px[1] > 150 && px[1] > px[0] + 80 && px[1] > px[2] + 80)
                green_count++;
            if (px[2] > 150 && px[2] > px[0] + 80 && px[2] > px[1] + 80)
                blue_count++;
        }
        dvz_free(rgba);
        if (red_count > 0 && green_count > 0 && blue_count > 0)
            break;
    }
    AT(red_count > 0);
    AT(green_count > 0);
    AT(blue_count > 0);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure overlapping point visuals use depth testing in a normal non-EDL pass.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_point_depth_orders_overlap(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);

    DvzVisual* near_visual = dvz_point(scene, 0);
    DvzVisual* far_visual = dvz_point(scene, 0);
    AT(near_visual != NULL);
    AT(far_visual != NULL);

    float near_pos[3] = {0.0f, 0.0f, 0.1f};
    float far_pos[3] = {0.0f, 0.0f, 0.8f};
    DvzColor near_color = {32, 64, 255, 255};
    DvzColor far_color = {255, 32, 32, 255};
    float size = 36.0f;

    AT(dvz_visual_set_data(near_visual, "position", near_pos, 1) == 0);
    AT(dvz_visual_set_data(near_visual, "color", &near_color, 1) == 0);
    AT(dvz_visual_set_data(near_visual, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, near_visual, NULL) == 0);

    AT(dvz_visual_set_data(far_visual, "position", far_pos, 1) == 0);
    AT(dvz_visual_set_data(far_visual, "color", &far_color, 1) == 0);
    AT(dvz_visual_set_data(far_visual, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, far_visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_point_depth_orders_overlap skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(center[2] > 180);
    AT(center[2] > center[0] + 40);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure point depth cueing darkens farther points in an offscreen render.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_point_depth_cue_darkens_far(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);

    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);

    vec3 positions[2] = {{-0.45f, 0.0f, 0.0f}, {0.45f, 0.0f, 0.8f}};
    DvzColor colors[2] = {{255, 64, 64, 255}, {255, 64, 64, 255}};
    float sizes[2] = {20.0f, 20.0f};

    AT(dvz_visual_set_data(visual, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 2) == 0);
    AT(dvz_visual_set_depth_cue(
           visual, &(DvzDepthCueDesc){
                       DVZ_STRUCT_INIT_FIELDS(DvzDepthCueDesc),
                       .mode = DVZ_DEPTH_CUE_DARKEN,
                       .metric = DVZ_DEPTH_CUE_METRIC_EYE_DISTANCE,
                       .falloff = DVZ_DEPTH_CUE_FALLOFF_EXPONENTIAL,
                       .near_depth = 0.50f,
                       .far_depth = 1.0f,
                       .strength = 1.0f,
                       .density = 3.0f,
                       .background_color = {0.0f, 0.0f, 0.0f, 1.0f},
                   }) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_point_depth_cue_darkens_far skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint8_t* near_px = _pixel_at(rgba, width, height, width / 4, height / 2);
    const uint8_t* far_px = _pixel_at(rgba, width, height, (3 * width) / 4, height / 2);
    AT(near_px[0] > 180);
    AT(far_px[0] + 80 < near_px[0]);

    dvz_free(rgba);
    rgba = NULL;

    /* NONE must remove cueing on the same retained visual, including its far point. */
    DvzDepthCueDesc disabled_cue = dvz_depth_cue_desc();
    disabled_cue.mode = DVZ_DEPTH_CUE_NONE;
    AT(dvz_visual_set_depth_cue(visual, &disabled_cue) == DVZ_OK);
    dvz_app_run(app, 1);
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == DVZ_OK);
    near_px = _pixel_at(rgba, width, height, width / 4, height / 2);
    far_px = _pixel_at(rgba, width, height, (3 * width) / 4, height / 2);
    AT(near_px[0] > 180);
    for (uint32_t c = 0; c < 3; c++)
        AT(abs((int)near_px[c] - (int)far_px[c]) <= 1);

    /* Explicit NONE and the existing NULL disable route must produce the same image. */
    uint8_t* disabled_rgba = rgba;
    rgba = NULL;
    AT(dvz_visual_set_depth_cue(visual, NULL) == DVZ_OK);
    dvz_app_run(app, 1);
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == DVZ_OK);
    AT(memcmp(disabled_rgba, rgba, (size_t)width * height * 4) == 0);
    dvz_free(disabled_rgba);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure the default point shader's analytic edge coverage reaches the color target.
 *
 * This catches regressions where the shader computes fractional edge alpha but the point draw uses
 * a non-blended opaque pipeline, producing a binary/aliased circle.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_point_default_edge_has_fractional_pixels(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));

    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);
    vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor color[1] = {{255, 255, 255, 255}};
    float size[1] = {28.0f};
    AT(dvz_visual_set_data(visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(visual, "color", color, 1) == 0);
    AT(dvz_visual_set_data(visual, "size", size, 1) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_point_default_edge_has_fractional_pixels skipped: GPU context "
            "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    uint32_t bright_count = 0;
    uint32_t fractional_count = 0;
    for (uint32_t y = 16; y < 48; y++)
    {
        for (uint32_t x = 16; x < 48; x++)
        {
            const uint8_t* px = _pixel_at(rgba, width, height, x, y);
            if (px[0] > 240 && px[1] > 240 && px[2] > 240)
                bright_count++;
            if (px[0] > 8 && px[0] < 240 && abs((int)px[0] - (int)px[1]) <= 3 &&
                abs((int)px[0] - (int)px[2]) <= 3)
                fractional_count++;
        }
    }
    AT(bright_count > 100);
    AT(fractional_count >= 8);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_has_nonblank_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    /* Build scene with ONE large yellow point at center. */
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanelDesc desc = {0.0f, 0.0f, 1.0f, 1.0f};
    DvzPanel* panel = dvz_panel(figure, &desc);
    AT(panel != NULL);
    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);

    float position[3] = {0.0f, 0.0f, 0.0f};
    DvzColor color = {255, 255, 0, 255}; /* yellow */
    float size = 32.0f;
    AT(dvz_visual_set_data(visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(visual, "color", &color, 1) == 0);
    AT(dvz_visual_set_data(visual, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_has_nonblank_pixels skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    /* Count pixels with r>200 && g>200 (yellow-ish from the point). */
    uint32_t yellow_count = 0;
    for (uint32_t i = 0; i < width * height; i++)
    {
        uint8_t* pixel = &rgba[4 * i];
        if (pixel[0] > 200 && pixel[1] > 200)
            yellow_count++;
    }
    AT(yellow_count > 0);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Render one small path into a 96x96 offscreen capture.
 *
 * @param suite the test suite
 * @param point_count number of object-space path positions
 * @param positions object-space path positions
 * @param stroke_width screen-space stroke width in pixels
 * @param start_cap start cap
 * @param end_cap end cap
 * @param join path join
 * @param miter_limit miter limit
 * @param camera optional perspective camera descriptor
 * @param out output capture whose RGBA storage is owned by the caller
 * @param projected optional output projected centerline in capture pixels
 * @param alpha authored path alpha; partial alpha selects source-over blending
 * @return 0 on success, -1 when GPU setup is unavailable
 */
static int _app_capture_path(
    TstContext* suite, uint32_t point_count, vec3* positions, float stroke_width,
    DvzSegmentCap start_cap, DvzSegmentCap end_cap, DvzPathJoin join, float miter_limit,
    const DvzCameraDesc* camera, AppRgbaCapture* out, vec2* projected, uint8_t alpha)
{
    ANN(suite);
    ANN(positions);
    ANN(out);
    AT(point_count >= 2 && point_count <= 16);
    *out = (AppRgbaCapture){0};

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 96, 96, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    if (camera != NULL)
        AT(dvz_panel_set_camera_desc(panel, camera) == DVZ_OK);
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));

    DvzVisual* visual = dvz_path(scene, 0);
    AT(visual != NULL);
    DvzColor colors[16] = {0};
    float widths[16] = {0};
    for (uint32_t i = 0; i < point_count; i++)
    {
        colors[i] = dvz_color_rgba(255, 0, 0, alpha);
        widths[i] = stroke_width;
    }
    AT(dvz_visual_set_alpha_mode(
           visual, alpha == 255 ? DVZ_ALPHA_OPAQUE : DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "position", positions, point_count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", colors, point_count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, point_count) == DVZ_OK);
    AT(dvz_path_set_caps(visual, start_cap, end_cap) == DVZ_OK);
    AT(dvz_path_set_join(visual, join, miter_limit) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        dvz_scene_destroy(scene);
        return -1;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 96, 96);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    dvz_app_run(app, 1);

    AT(dvz_canvas_capture_rgba(canvas, &out->width, &out->height, &out->rgba) == DVZ_OK);
    ANN(out->rgba);
    AT(out->width == 96);
    AT(out->height == 96);
    if (projected != NULL)
    {
        DvzMVP mvp = {0};
        _scene_panel_apply_mvp(panel, &mvp);
        for (uint32_t i = 0; i < point_count; i++)
        {
            if (!isfinite(positions[i][0]) || !isfinite(positions[i][1]) ||
                !isfinite(positions[i][2]))
            {
                projected[i][0] = projected[i][1] = NAN;
                continue;
            }
            vec4 world = {positions[i][0], positions[i][1], positions[i][2], 1.0f};
            vec4 model = {0}, view = {0}, clip = {0};
            glm_mat4_mulv(mvp.model, world, model);
            glm_mat4_mulv(mvp.view, model, view);
            glm_mat4_mulv(mvp.proj, view, clip);
            AT(clip[3] > 0.0f);
            projected[i][0] = 48.0f * (1.0f + clip[0] / clip[3]);
            projected[i][1] = 48.0f * (1.0f - clip[1] / clip[3]);
        }
    }

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure a path crossing behind the camera does not mirror across the viewport.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_path_clips_behind_camera(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzCameraDesc camera = dvz_camera_desc();
    camera.projection.fov_y = GLM_PI_4f;
    camera.projection.near_clip = 0.1f;
    camera.projection.far_clip = 100.0f;
    vec3 positions[2] = {{0.45f, 0.0f, 0.0f}, {0.45f, 0.0f, 3.5f}};
    AppRgbaCapture capture = {0};
    if (_app_capture_path(
            suite, 2, positions, 12.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_PATH_JOIN_ROUND, 4.0f, &camera, &capture, NULL, 255) != 0)
    {
        log_warn("behind-camera path clipping test skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    uint32_t visible_count = 0;
    uint32_t mirrored_count = 0;
    for (uint32_t y = 0; y < capture.height; y++)
    {
        for (uint32_t x = 0; x < capture.width; x++)
        {
            const uint8_t* px = _pixel_at(capture.rgba, capture.width, capture.height, x, y);
            if (px[0] <= 100 || px[0] <= px[1] + 45 || px[0] <= px[2] + 45)
                continue;
            if (x >= capture.width / 2u)
                visible_count++;
            else if (x < capture.width / 3u)
                mirrored_count++;
        }
    }
    AT(visible_count > 0);
    AT(mirrored_count == 0);

    dvz_free(capture.rgba);
    return 0;
}



/**
 * Ensure a thick path remains visible when its centerline is just outside the viewport.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_path_preserves_lateral_stroke_overlap(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    vec3 positions[2] = {{1.08f, -0.60f, 0.0f}, {1.08f, +0.60f, 0.0f}};
    AppRgbaCapture capture = {0};
    if (_app_capture_path(
            suite, 2, positions, 16.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_PATH_JOIN_ROUND, 4.0f, NULL, &capture, NULL, 255) != 0)
    {
        log_warn("lateral path stroke overlap test skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    uint32_t edge_count = 0;
    for (uint32_t y = 0; y < capture.height; y++)
    {
        for (uint32_t x = capture.width - 8u; x < capture.width; x++)
        {
            const uint8_t* px = _pixel_at(capture.rgba, capture.width, capture.height, x, y);
            if (px[0] > 100 && px[0] > px[1] + 45 && px[0] > px[2] + 45)
                edge_count++;
        }
    }
    AT(edge_count > 0);

    dvz_free(capture.rgba);
    return 0;
}



/**
 * Ensure a rotated square cap remains visible when only its corner overlaps the viewport.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_path_preserves_rotated_cap_overlap(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    vec3 positions[2] = {{1.22f, 0.00f, 0.0f}, {1.70f, 0.48f, 0.0f}};
    AppRgbaCapture capture = {0};
    if (_app_capture_path(
            suite, 2, positions, 16.0f, DVZ_SEGMENT_CAP_SQUARE, DVZ_SEGMENT_CAP_BUTT,
            DVZ_PATH_JOIN_ROUND, 4.0f, NULL, &capture, NULL, 255) != 0)
    {
        log_warn("rotated path cap overlap test skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    uint32_t edge_count = 0;
    for (uint32_t y = 0; y < capture.height; y++)
    {
        for (uint32_t x = capture.width - 8u; x < capture.width; x++)
        {
            const uint8_t* px = _pixel_at(capture.rgba, capture.width, capture.height, x, y);
            if (px[0] > 100 && px[0] > px[1] + 45 && px[0] > px[2] + 45)
                edge_count++;
        }
    }
    AT(edge_count > 0);

    dvz_free(capture.rgba);
    return 0;
}



/**
 * Ensure an offscreen path centerline does not discard an overlapping miter join.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_path_preserves_miter_join_overlap(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    vec3 positions[3] = {
        {1.17f, -0.02f, 0.0f},
        {1.12f, +0.00f, 0.0f},
        {1.17f, +0.02f, 0.0f},
    };
    AppRgbaCapture capture = {0};
    if (_app_capture_path(
            suite, 3, positions, 8.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_PATH_JOIN_MITER, 4.0f, NULL, &capture, NULL, 255) != 0)
    {
        log_warn("path miter overlap test skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    uint32_t edge_count = 0;
    for (uint32_t y = 0; y < capture.height; y++)
    {
        for (uint32_t x = capture.width - 8u; x < capture.width; x++)
        {
            const uint8_t* px = _pixel_at(capture.rgba, capture.width, capture.height, x, y);
            if (px[0] > 100 && px[0] > px[1] + 45 && px[0] > px[2] + 45)
                edge_count++;
        }
    }
    AT(edge_count > 0);

    dvz_free(capture.rgba);
    return 0;
}



/**
 * Ensure a sharp stroked path join contributes pixels at the join center.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_path_join_has_no_center_gap(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* visual = dvz_path(scene, 0);
    AT(visual != NULL);

    vec3 positions[3] = {
        {-0.75f, -0.45f, 0.0f},
        {0.0f, 0.0f, 0.0f},
        {0.75f, -0.45f, 0.0f},
    };
    DvzColor colors[3] = {
        {255, 0, 0, 255},
        {255, 0, 0, 255},
        {255, 0, 0, 255},
    };
    float widths[3] = {20.0f, 20.0f, 20.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 3) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 3) == 0);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, 3) == 0);
    AT(dvz_path_set_join(visual, DVZ_PATH_JOIN_ROUND, 4.0f) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_path_join_has_no_center_gap skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(center[0] > 120);
    AT(center[0] > center[1] + 40);
    AT(center[0] > center[2] + 40);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Measure pixel distance to one projected authored segment, including repeated endpoints.
 *
 * @param a segment start
 * @param b segment end
 * @param x pixel center x
 * @param y pixel center y
 * @return shortest pixel distance
 */
static float _app_path_segment_distance(const vec2 a, const vec2 b, float x, float y)
{
    float dx = b[0] - a[0], dy = b[1] - a[1];
    float length2 = dx * dx + dy * dy;
    float t = length2 > 0.0f ? ((x - a[0]) * dx + (y - a[1]) * dy) / length2 : 0.0f;
    t = fminf(fmaxf(t, 0.0f), 1.0f);
    return hypotf(x - a[0] - t * dx, y - a[1] - t * dy);
}



/**
 * Bound round strokes by their authored centerline and require solid interior coverage.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_round_degenerate_envelope(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    // Duplicate channel sites, subpixel edges, near reversals, and a point-only path.
    vec3 paths[][6] = {
        {{-0.6f, -0.4f, 0}, {-0.6f, -0.4f, 0}, {0, 0, 0},
         {0, 0, 0}, {0.6f, 0.4f, 0}, {0.6f, 0.4f, 0}},
        {{-0.4f, -0.3f, 0}, {0, 0, 0}, {-0.4f, -0.29f, 0},
         {-0.4f, -0.29f, 0}, {0.4f, 0.6f, 0}, {0.4f, 0.6f, 0}},
        {{-0.6f, -0.4f, 0}, {0, 0, 0}, {0.00001f, 0.00002f, 0},
         {0.00002f, 0.00001f, 0}, {0.6f, 0.4f, 0}, {0.6f, 0.4f, 0}},
        {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}},
        {{-0.4f, -0.3f, 0}, {0, 0, 1.0f}, {-0.2f, -0.145f, 1.5f},
         {-0.2f, -0.145f, 1.5f}, {0.4f, 0.6f, 0}, {0.4f, 0.6f, 0}},
        {{-0.6f, -0.4f, 0}, {0, 0, 0}, {-0.6f, -0.4f, 0},
         {-0.6f, -0.4f, 0}, {0, 0, 0}, {-0.6f, -0.4f, 0}},
    };
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[2] = 3.0f;
    camera.projection.fov_y = GLM_PI_4f;
    const float stroke_width = 7.0f;
    for (uint32_t k = 0; k < sizeof(paths) / sizeof(paths[0]); k++)
    {
        AppRgbaCapture capture = {0};
        vec2 projected[6] = {0};
        if (_app_capture_path(
                suite, 6, paths[k], stroke_width, DVZ_SEGMENT_CAP_ROUND,
                DVZ_SEGMENT_CAP_ROUND, DVZ_PATH_JOIN_ROUND, 4.0f,
                k == 4 ? &camera : NULL, &capture, projected, 255) != 0)
        {
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        uint32_t interior = 0;
        for (uint32_t y = 0; y < capture.height; y++)
        {
            for (uint32_t x = 0; x < capture.width; x++)
            {
                float distance = INFINITY;
                for (uint32_t i = 0; i + 1 < 6; i++)
                    distance = fminf(distance, _app_path_segment_distance(
                        projected[i], projected[i + 1], x + 0.5f, y + 0.5f));
                const uint8_t* px = _pixel_at(capture.rgba, capture.width, capture.height, x, y);
                if (px[0] > 5)
                    AT(distance <= stroke_width * 0.5f + 1.5f);
                if (distance < stroke_width * 0.5f - 1.5f)
                {
                    if (px[0] <= 120)
                        log_warn("round capsule case %u pixel (%u,%u) distance %.3f red %u",
                                 k, x, y, distance, px[0]);
                    AT(px[0] > 120);
                    interior++;
                }
            }
        }
        AT(interior > 0);
        dvz_free(capture.rgba);
    }
    return 0;
}



/**
 * Render rows with a NaN or Inf coordinate as stroke breaks with authored caps at run ends.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_nonfinite_rows_break_stroke(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    // Nine collinear rows 9.6 px apart. Each mask marks the invalid rows: middle, pair,
    // isolated finite point, first and last, and all rows.
    const uint32_t masks[] = {
        1u << 4, (1u << 3) | (1u << 4), (1u << 3) | (1u << 5), (1u << 0) | (1u << 8), 0x1FFu};
    const DvzPathJoin joins[] = {DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_BEVEL, DVZ_PATH_JOIN_ROUND};
    const DvzSegmentCap caps[] = {DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_ROUND};
    const float stroke_width = 8.0f;
    const float half_width = 0.5f * stroke_width;
    for (uint32_t k = 0; k < sizeof(masks) / sizeof(masks[0]); k++)
    {
        for (uint32_t combo = 0; combo < 6; combo++)
        {
            // Every join and cap pair for the middle break; three pairs elsewhere.
            if (k > 0 && combo % 2 != 0)
                continue;
            const DvzPathJoin join = joins[combo / 2];
            const DvzSegmentCap cap = caps[(combo / 2 + combo + k) % 2];
            vec3 positions[9] = {0};
            for (uint32_t i = 0; i < 9; i++)
            {
                positions[i][0] = -0.8f + 0.2f * (float)i;
                if (masks[k] & (1u << i))
                    positions[i][(i + k) % 3] = (i + k) % 2 ? INFINITY : NAN;
            }
            AppRgbaCapture capture = {0};
            vec2 projected[9] = {0};
            if (_app_capture_path(
                    suite, 9, positions, stroke_width, cap, cap, join, 4.0f, NULL, &capture,
                    projected, 255) != 0)
            {
                tst_skip(suite, "GPU context creation failed");
                return 0;
            }

            // Finite runs with at least two rows, as [first, last] capture x ranges.
            float runs[4][2] = {{0}};
            uint32_t run_count = 0;
            float center_y = 48.0f;
            for (uint32_t i = 0; i < 9;)
            {
                uint32_t j = i;
                while (j < 9 && (masks[k] & (1u << j)) == 0)
                    j++;
                if (j > i + 1)
                {
                    runs[run_count][0] = projected[i][0];
                    runs[run_count][1] = projected[j - 1][0];
                    center_y = projected[i][1];
                    run_count++;
                }
                i = j + 1;
            }
            const float extension = cap == DVZ_SEGMENT_CAP_BUTT ? 0.0f : half_width;
            uint32_t interior = 0;
            for (uint32_t y = 0; y < capture.height; y++)
            {
                for (uint32_t x = 0; x < capture.width; x++)
                {
                    const float cx = (float)x + 0.5f;
                    const float dy = fabsf((float)y + 0.5f - center_y);
                    bool must_ink = false;
                    bool may_ink = false;
                    for (uint32_t r = 0; r < run_count; r++)
                    {
                        must_ink = must_ink || (cx > runs[r][0] + 1.5f && cx < runs[r][1] - 1.5f &&
                                                dy < half_width - 1.5f);
                        may_ink = may_ink ||
                                  (cx > runs[r][0] - extension - 1.5f &&
                                   cx < runs[r][1] + extension + 1.5f && dy < half_width + 1.5f);
                    }
                    const uint8_t* px =
                        _pixel_at(capture.rgba, capture.width, capture.height, x, y);
                    if ((must_ink && px[0] <= 120) || (!may_ink && px[0] > 5))
                        log_warn(
                            "nonfinite path case %u join %d cap %d pixel (%u,%u) red %u", k, join,
                            cap, x, y, px[0]);
                    if (must_ink)
                    {
                        AT(px[0] > 120);
                        interior++;
                    }
                    if (!may_ink)
                        AT(px[0] <= 5);
                }
            }
            AT((interior > 0) == (run_count > 0));
            dvz_free(capture.rgba);
        }
    }
    return 0;
}



/**
 * Ensure ordinary translucent round joins apply alpha once after subdivision and duplication.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_round_alpha_subdivision(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    vec3 line[2] = {{-0.6f, -0.3f, 0}, {0.6f, 0.3f, 0}};
    vec3 subdivided[7] = {
        {-0.6f, -0.3f, 0}, {-0.6f, -0.3f, 0}, {-0.3f, -0.15f, 0},
        {0, 0, 0}, {0, 0, 0}, {0.3f, 0.15f, 0}, {0.6f, 0.3f, 0},
    };
    AppRgbaCapture baseline = {0}, split = {0};
    if (_app_capture_path(
            suite, 2, line, 9.0f, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_ROUND,
            DVZ_PATH_JOIN_ROUND, 4.0f, NULL, &baseline, NULL, 128) != 0)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    AT(_app_capture_path(
           suite, 7, subdivided, 9.0f, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_ROUND,
           DVZ_PATH_JOIN_ROUND, 4.0f, NULL, &split, NULL, 128) == 0);
    uint32_t colored = 0;
    for (uint32_t i = 0; i < 96 * 96; i++)
    {
        // A subdivision is a representation change; no bright join disks,
        // dark seams, or doubled source alpha may appear in the captured stroke.
        AT(abs((int)baseline.rgba[4 * i] - (int)split.rgba[4 * i]) <= 2);
        if (baseline.rgba[4 * i] > 40)
            colored++;
    }
    AT(colored > 0);
    dvz_free(baseline.rgba);
    dvz_free(split.rgba);
    return 0;
}



/**
 * Render a dense opaque red path on black into a wide offscreen capture.
 *
 * @param suite the test suite
 * @param width capture width in pixels
 * @param height capture height in pixels
 * @param point_count number of object-space path positions
 * @param positions object-space path positions
 * @param stroke_width screen-space stroke width in pixels
 * @param join path join, with miter limit 4
 * @param out output capture whose RGBA storage is owned by the caller
 * @param projected output projected centerline in capture pixels
 * @return 0 on success, -1 when GPU setup is unavailable
 */
static int _app_capture_dense_path(
    TstContext* suite, uint32_t width, uint32_t height, uint32_t point_count, vec3* positions,
    float stroke_width, DvzPathJoin join, AppRgbaCapture* out, vec2* projected)
{
    ANN(suite);
    ANN(positions);
    ANN(out);
    ANN(projected);
    *out = (AppRgbaCapture){0};

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, width, height, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));

    DvzVisual* visual = dvz_path(scene, 0);
    AT(visual != NULL);
    DvzColor* colors = (DvzColor*)dvz_calloc(point_count, sizeof(DvzColor));
    float* widths = (float*)dvz_calloc(point_count, sizeof(float));
    ANN(colors);
    ANN(widths);
    for (uint32_t i = 0; i < point_count; i++)
    {
        colors[i] = dvz_color_rgba(255, 0, 0, 255);
        widths[i] = stroke_width;
    }
    AT(dvz_visual_set_data(visual, "position", positions, point_count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", colors, point_count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, point_count) == DVZ_OK);
    dvz_free(colors);
    dvz_free(widths);
    AT(dvz_path_set_caps(visual, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_ROUND) == DVZ_OK);
    AT(dvz_path_set_join(visual, join, 4.0f) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        dvz_scene_destroy(scene);
        return -1;
    }
    DvzView* win = dvz_view_offscreen(app, figure, width, height);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    dvz_app_run(app, 1);
    AT(dvz_canvas_capture_rgba(canvas, &out->width, &out->height, &out->rgba) == DVZ_OK);
    ANN(out->rgba);
    AT(out->width == width);
    AT(out->height == height);

    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);
    for (uint32_t i = 0; i < point_count; i++)
    {
        vec4 world = {positions[i][0], positions[i][1], positions[i][2], 1.0f};
        vec4 model = {0}, view = {0}, clip = {0};
        glm_mat4_mulv(mvp.model, world, model);
        glm_mat4_mulv(mvp.view, model, view);
        glm_mat4_mulv(mvp.proj, view, clip);
        AT(clip[3] > 0.0f);
        projected[i][0] = 0.5f * width * (1.0f + clip[0] / clip[3]);
        projected[i][1] = 0.5f * height * (1.0f - clip[1] / clip[3]);
    }

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Return the exact projected centerline y range inside the pixel column [c, c + 1).
 *
 * @param point_count number of projected rows
 * @param projected projected centerline in capture pixels
 * @param column pixel column
 * @param out_min output minimum y
 * @param out_max output maximum y
 * @return whether any segment crosses the column
 */
static bool _app_path_column_extrema(
    uint32_t point_count, vec2* projected, uint32_t column, float* out_min, float* out_max)
{
    const float c0 = (float)column, c1 = (float)column + 1.0f;
    float lo = INFINITY, hi = -INFINITY;
    for (uint32_t i = 0; i + 1 < point_count; i++)
    {
        const float* a = projected[i];
        const float* b = projected[i + 1];
        if (fmaxf(a[0], b[0]) < c0 || fminf(a[0], b[0]) >= c1)
            continue;
        const float dx = b[0] - a[0];
        float t0 = 0.0f, t1 = 1.0f;
        if (dx != 0.0f)
        {
            const float ta = (c0 - a[0]) / dx, tb = (c1 - a[0]) / dx;
            t0 = fminf(fmaxf(fminf(ta, tb), 0.0f), 1.0f);
            t1 = fminf(fmaxf(fmaxf(ta, tb), 0.0f), 1.0f);
        }
        const float ya = a[1] + t0 * (b[1] - a[1]), yb = a[1] + t1 * (b[1] - a[1]);
        lo = fminf(lo, fminf(ya, yb));
        hi = fmaxf(hi, fmaxf(ya, yb));
    }
    *out_min = lo;
    *out_max = hi;
    return lo <= hi;
}



/**
 * Keep one-sample spikes and column extrema of dense noisy series for every join.
 *
 * The series has about 14 samples per pixel, a deterministic +-2 px or +-20 px noise baseline
 * and one sample reaching far down. Each capture is checked against the projected centerline:
 * ink must reach the spike tip and the exact minimum and maximum of every column near it, and
 * no ink may leave the stroke envelope. Miter and bevel joins end flat at the tip; round joins
 * may extend it by their radius.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_dense_spike_reaches_extrema(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const uint32_t width = 320, height = 160, n = 4001, k = n / 2;
    const float amplitudes[] = {0.025f, 0.25f};
    const float stroke_widths[] = {1.0f, 3.0f};
    const DvzPathJoin joins[] = {DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_ROUND, DVZ_PATH_JOIN_BEVEL};
    vec3* positions = (vec3*)dvz_calloc(n, sizeof(vec3));
    vec2* projected = (vec2*)dvz_calloc(n, sizeof(vec2));
    ANN(positions);
    ANN(projected);

    for (uint32_t a = 0; a < 2; a++)
    {
        uint32_t state = 1234u;
        for (uint32_t i = 0; i < n; i++)
        {
            state = state * 1664525u + 1013904223u;
            const float noise = (float)(state >> 8) / 16777216.0f * 2.0f - 1.0f;
            positions[i][0] = -0.9f + 1.8f * (float)i / (float)(n - 1);
            positions[i][1] = amplitudes[a] * noise;
            positions[i][2] = 0.0f;
        }
        positions[k][1] = -0.8f;

        for (uint32_t c = 0; c < 6; c++)
        {
            const float stroke_width = stroke_widths[c / 3];
            const DvzPathJoin join = joins[c % 3];
            AppRgbaCapture capture = {0};
            if (_app_capture_dense_path(
                    suite, width, height, n, positions, stroke_width, join, &capture, projected) !=
                0)
            {
                dvz_free(positions);
                dvz_free(projected);
                tst_skip(suite, "GPU context creation failed");
                return 0;
            }
            const float tip_x = projected[k][0], tip_y = projected[k][1];
            const uint32_t first = (uint32_t)(tip_x - 12.0f), last = (uint32_t)(tip_x + 12.0f);

            // The spike reaches its tip row within one column of the tip.
            int32_t reach = -1;
            for (uint32_t x = (uint32_t)tip_x - 1u; x <= (uint32_t)tip_x + 1u; x++)
                for (uint32_t y = 0; y < height; y++)
                    if (_pixel_at(capture.rgba, width, height, x, y)[0] > 96 && (int32_t)y > reach)
                        reach = (int32_t)y;
            if (reach < (int32_t)floorf(tip_y) - 1)
                log_warn(
                    "dense spike amp %g width %g join %d reaches row %d, tip %.2f", amplitudes[a],
                    stroke_width, join, reach, tip_y);
            AT(reach >= (int32_t)floorf(tip_y) - 1);

            // Ink reaches the exact centerline extrema of every column near the spike.
            for (uint32_t x = first; x <= last; x++)
            {
                float ymin = 0, ymax = 0;
                AT(_app_path_column_extrema(n, projected, x, &ymin, &ymax));
                int32_t top = -1, bottom = -1;
                for (uint32_t y = 0; y < height; y++)
                {
                    if (_pixel_at(capture.rgba, width, height, x, y)[0] <= 96)
                        continue;
                    if (top < 0)
                        top = (int32_t)y;
                    bottom = (int32_t)y;
                }
                const bool ok = top >= 0 && top <= (int32_t)floorf(ymin) + 1 &&
                                bottom >= (int32_t)floorf(ymax) - 1;
                if (!ok)
                    log_warn(
                        "dense spike amp %g width %g join %d column %u ink [%d, %d] "
                        "centerline [%.2f, %.2f]",
                        amplitudes[a], stroke_width, join, x, top, bottom, ymin, ymax);
                AT(ok);
            }

            // No ink leaves the stroke envelope: half width plus antialiasing, or the miter
            // limit length for miter joins; flat miter and bevel ends do not overshoot the tip.
            const float half = 0.5f * stroke_width;
            const float envelope = (join == DVZ_PATH_JOIN_MITER ? 4.0f * half : half) + 1.5f;
            const float tip_bound = tip_y + (join == DVZ_PATH_JOIN_ROUND ? half : 0.0f) + 1.5f;
            for (uint32_t x = first; x <= last; x++)
            {
                for (uint32_t y = 0; y < height; y++)
                {
                    if (_pixel_at(capture.rgba, width, height, x, y)[0] <= 32)
                        continue;
                    AT((float)y + 0.5f <= tip_bound);
                    float distance = INFINITY;
                    for (uint32_t i = 0; i + 1 < n; i++)
                    {
                        if (fminf(projected[i][0], projected[i + 1][0]) > x + 0.5f + envelope ||
                            fmaxf(projected[i][0], projected[i + 1][0]) < x + 0.5f - envelope)
                            continue;
                        distance = fminf(
                            distance, _app_path_segment_distance(
                                          projected[i], projected[i + 1], x + 0.5f, y + 0.5f));
                    }
                    if (distance > envelope)
                        log_warn(
                            "dense spike amp %g width %g join %d pixel (%u,%u) distance "
                            "%.2f",
                            amplitudes[a], stroke_width, join, x, y, distance);
                    AT(distance <= envelope);
                }
            }
            dvz_free(capture.rgba);
        }
    }
    dvz_free(positions);
    dvz_free(projected);
    return 0;
}



/**
 * Return the largest red value of a capture.
 *
 * @param capture RGBA capture
 * @return maximum red channel value
 */
static uint8_t _app_capture_max_red(const AppRgbaCapture* capture)
{
    ANN(capture);
    uint8_t value = 0;
    for (uint32_t i = 0; i < capture->width * capture->height; i++)
        if (capture->rgba[4 * i] > value)
            value = capture->rgba[4 * i];
    return value;
}



/**
 * Apply translucent authored alpha once at ordinary miter, round and bevel joins.
 *
 * A collinear subdivision must match the unsplit line, and a 90 degree or 120 degree turn must
 * neither exceed the single-layer red value (doubled alpha) nor leave a seam at the joint.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_joins_apply_alpha_once(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const DvzPathJoin joins[] = {DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_ROUND, DVZ_PATH_JOIN_BEVEL};
    vec3 line[2] = {{-0.6f, -0.3f, 0}, {0.6f, 0.3f, 0}};
    vec3 subdivided[5] = {
        {-0.6f, -0.3f, 0}, {-0.3f, -0.15f, 0}, {0, 0, 0}, {0.3f, 0.15f, 0}, {0.6f, 0.3f, 0}};
    vec3 turns[2][3] = {
        {{-0.6f, -0.5f, 0}, {0.0f, -0.5f, 0}, {0.0f, 0.6f, 0}},
        {{-0.6f, -0.4f, 0}, {0.0f, -0.4f, 0}, {-0.35f, 0.2062f, 0}},
    };
    for (uint32_t j = 0; j < 3; j++)
    {
        AppRgbaCapture baseline = {0}, split = {0};
        if (_app_capture_path(
                suite, 2, line, 9.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT, joins[j], 4.0f,
                NULL, &baseline, NULL, 128) != 0)
        {
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        AT(_app_capture_path(
               suite, 5, subdivided, 9.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT, joins[j],
               4.0f, NULL, &split, NULL, 128) == 0);
        const uint8_t single = _app_capture_max_red(&baseline);
        AT(single > 40);
        for (uint32_t i = 0; i < 96 * 96; i++)
            AT(abs((int)baseline.rgba[4 * i] - (int)split.rgba[4 * i]) <= 2);

        for (uint32_t t = 0; t < 2; t++)
        {
            AppRgbaCapture turn = {0};
            vec2 projected[3] = {0};
            AT(_app_capture_path(
                   suite, 3, turns[t], 9.0f, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT, joins[j],
                   4.0f, NULL, &turn, projected, 128) == 0);
            const uint8_t peak = _app_capture_max_red(&turn);
            if (peak > single + 2)
                log_warn("join %d turn %u red %u exceeds one layer %u", joins[j], t, peak, single);
            AT(peak <= single + 2);
            // No seam along the bisector on the inner side, where both segment rectangles
            // overlap and every join keeps one full layer.
            float in_x = projected[1][0] - projected[0][0],
                  in_y = projected[1][1] - projected[0][1];
            float out_x = projected[2][0] - projected[1][0],
                  out_y = projected[2][1] - projected[1][1];
            const float in_l = hypotf(in_x, in_y), out_l = hypotf(out_x, out_y);
            float m_x = in_x / in_l - out_x / out_l, m_y = in_y / in_l - out_y / out_l;
            const float m_l = hypotf(m_x, m_y);
            for (uint32_t step = 0; step <= 2; step++)
            {
                const uint32_t x = (uint32_t)(projected[1][0] - step * m_x / m_l);
                const uint32_t y = (uint32_t)(projected[1][1] - step * m_y / m_l);
                const uint8_t red = _pixel_at(turn.rgba, 96, 96, x, y)[0];
                if (red + 2 < single)
                    log_warn(
                        "join %d turn %u inner bisector pixel (%u,%u) red %u below one layer "
                        "%u",
                        joins[j], t, x, y, red, single);
                AT(red + 2 >= single);
            }
            dvz_free(turn.rgba);
        }
        dvz_free(baseline.rgba);
        dvz_free(split.rgba);
    }
    return 0;
}



/**
 * Draw sharp miters within the miter limit and fall back to bevels beyond it.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_miter_limit_falls_back_to_bevel(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const float stroke_width = 20.0f;
    // A 90 degree turn has miter ratio sqrt(2), below the limit of 4.
    vec3 right[3] = {{-0.6f, -0.3f, 0}, {0.2f, -0.3f, 0}, {0.2f, 0.6f, 0}};
    AppRgbaCapture miter = {0}, bevel = {0};
    vec2 projected[3] = {0};
    if (_app_capture_path(
            suite, 3, right, stroke_width, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
            DVZ_PATH_JOIN_MITER, 4.0f, NULL, &miter, projected, 255) != 0)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    AT(_app_capture_path(
           suite, 3, right, stroke_width, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
           DVZ_PATH_JOIN_BEVEL, 4.0f, NULL, &bevel, NULL, 255) == 0);
    // The outer corner lies at half the width along both normals: (+x, +y) in capture pixels.
    // Sample 80% of the way from the joint to the sharp corner, beyond the bevel edge.
    const float half = 0.5f * stroke_width;
    const uint32_t cx = (uint32_t)(projected[1][0] + 0.8f * half);
    const uint32_t cy = (uint32_t)(projected[1][1] + 0.8f * half);
    AT(_pixel_at(miter.rgba, 96, 96, cx, cy)[0] > 200);
    AT(_pixel_at(bevel.rgba, 96, 96, cx, cy)[0] < 40);
    dvz_free(miter.rgba);
    dvz_free(bevel.rgba);

    // A 160 degree turn has miter ratio 1 / cos(80 deg) > 5.7, beyond the limit: miter equals
    // bevel instead of a clipped spike.
    vec3 sharp[3] = {{-0.6f, 0.0f, 0}, {0.3f, 0.0f, 0}, {-0.6f, 0.3283f, 0}};
    AT(_app_capture_path(
           suite, 3, sharp, stroke_width, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
           DVZ_PATH_JOIN_MITER, 4.0f, NULL, &miter, projected, 255) == 0);
    AT(_app_capture_path(
           suite, 3, sharp, stroke_width, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT,
           DVZ_PATH_JOIN_BEVEL, 4.0f, NULL, &bevel, NULL, 255) == 0);
    // The bevel reaches past the joint only by the outgoing segment's outer corner.
    float dir_x = projected[2][0] - projected[1][0], dir_y = projected[2][1] - projected[1][1];
    const float max_x = projected[1][0] + half * fabsf(dir_y) / hypotf(dir_x, dir_y) + 1.5f;
    uint32_t inked = 0;
    for (uint32_t y = 0; y < 96; y++)
    {
        for (uint32_t x = 0; x < 96; x++)
        {
            const uint8_t m = _pixel_at(miter.rgba, 96, 96, x, y)[0];
            AT(abs((int)m - (int)_pixel_at(bevel.rgba, 96, 96, x, y)[0]) <= 2);
            if (m > 32)
            {
                AT((float)x + 0.5f <= max_x);
                inked++;
            }
        }
    }
    AT(inked > 0);
    dvz_free(miter.rgba);
    dvz_free(bevel.rgba);
    return 0;
}



/**
 * One path fixture rendered by _app_capture_path_fixture().
 */
typedef struct
{
    uint32_t width;
    uint32_t height;
    uint32_t point_count;
    const vec3* positions;
    const float* widths;
    DvzSegmentCap start_cap;
    DvzSegmentCap end_cap;
    DvzPathJoin join;
    float miter_limit;
    const DvzCameraDesc* camera;
    uint8_t alpha;
    uint32_t sample_count;
} AppPathFixture;



/**
 * Render one red path with per-point widths on black into an offscreen capture.
 *
 * @param suite the test suite
 * @param fixture the path fixture, with at most 16 points
 * @param out output capture whose RGBA storage is owned by the caller
 * @param clip optional output scene clip position of every point
 * @return 0 on success, -1 when GPU setup is unavailable, 1 when MSAA is unavailable
 */
static int _app_capture_path_fixture(
    TstContext* suite, const AppPathFixture* fixture, AppRgbaCapture* out, vec4* clip)
{
    ANN(suite);
    ANN(fixture);
    ANN(fixture->positions);
    ANN(fixture->widths);
    ANN(out);
    AT(fixture->point_count >= 2 && fixture->point_count <= 16);
    *out = (AppRgbaCapture){0};

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, fixture->width, fixture->height, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    if (fixture->camera != NULL)
        AT(dvz_panel_set_camera_desc(panel, fixture->camera) == DVZ_OK);
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));
    if (fixture->sample_count > 1)
    {
        DvzMsaaDesc msaa = dvz_msaa_desc();
        msaa.enabled = true;
        msaa.sample_count = fixture->sample_count;
        msaa.alpha_to_coverage = false;
        if (dvz_panel_set_msaa(panel, &msaa) != DVZ_OK)
        {
            dvz_scene_destroy(scene);
            return 1;
        }
    }

    DvzVisual* visual = dvz_path(scene, 0);
    AT(visual != NULL);
    DvzColor colors[16] = {0};
    for (uint32_t i = 0; i < fixture->point_count; i++)
        colors[i] = dvz_color_rgba(255, 0, 0, fixture->alpha);
    AT(dvz_visual_set_alpha_mode(
           visual, fixture->alpha == 255 ? DVZ_ALPHA_OPAQUE : DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "position", fixture->positions, fixture->point_count) ==
       DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", colors, fixture->point_count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", fixture->widths, fixture->point_count) ==
       DVZ_OK);
    AT(dvz_path_set_caps(visual, fixture->start_cap, fixture->end_cap) == DVZ_OK);
    AT(dvz_path_set_join(visual, fixture->join, fixture->miter_limit) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        dvz_scene_destroy(scene);
        return -1;
    }
    DvzView* win = dvz_view_offscreen(app, figure, fixture->width, fixture->height);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    dvz_app_run(app, 1);
    AT(dvz_canvas_capture_rgba(canvas, &out->width, &out->height, &out->rgba) == DVZ_OK);
    ANN(out->rgba);
    AT(out->width == fixture->width);
    AT(out->height == fixture->height);
    if (clip != NULL)
    {
        DvzMVP mvp = {0};
        _scene_panel_apply_mvp(panel, &mvp);
        for (uint32_t i = 0; i < fixture->point_count; i++)
        {
            const float* p = fixture->positions[i];
            vec4 world = {p[0], p[1], p[2], 1.0f};
            vec4 model = {0}, view = {0};
            glm_mat4_mulv(mvp.model, world, model);
            glm_mat4_mulv(mvp.view, model, view);
            glm_mat4_mulv(mvp.proj, view, clip[i]);
        }
    }

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Convert a top-left capture pixel position into the default panel's NDC position.
 *
 * @param width capture width
 * @param height capture height
 * @param x pixel x
 * @param y pixel y
 * @param out output position, z = 0
 */
static void _app_px_to_ndc(uint32_t width, uint32_t height, double x, double y, vec3 out)
{
    out[0] = (float)(2.0 * x / width - 1.0);
    out[1] = (float)(1.0 - 2.0 * y / height);
    out[2] = 0.0f;
}



/**
 * Render one offscreen frame and capture it.
 *
 * @param app the offscreen app
 * @param canvas the view canvas
 * @param out_rgba output RGBA capture owned by the caller
 * @return whether a 64x64 capture was produced
 */
static bool _app_segment_capture(DvzApp* app, DvzCanvas* canvas, uint8_t** out_rgba)
{
    ANN(app);
    ANN(canvas);
    ANN(out_rgba);
    *out_rgba = NULL;
    uint32_t width = 0, height = 0;
    for (uint32_t frame = 0; frame < 2; frame++)
    {
        dvz_app_run(app, 1);
        dvz_free(*out_rgba);
        *out_rgba = NULL;
        if (dvz_canvas_capture_rgba(canvas, &width, &height, out_rgba) != 0)
            return false;
    }
    return *out_rgba != NULL && width == 64 && height == 64;
}



/**
 * Return whether one captured pixel matches an expected opaque color.
 *
 * @param rgba 64x64 RGBA capture
 * @param x pixel column
 * @param y pixel row
 * @param color expected color; zero channels must stay dark, full channels bright
 * @return whether the pixel matches
 */
static bool _app_segment_pixel_is(const uint8_t* rgba, uint32_t x, uint32_t y, DvzColor color)
{
    ANN(rgba);
    const uint8_t* pixel = _pixel_at(rgba, 64, 64, x, y);
    const uint8_t expected[3] = {color.r, color.g, color.b};
    for (uint32_t c = 0; c < 3; c++)
    {
        if (expected[c] == 255 ? pixel[c] < 230 : pixel[c] > 24)
        {
            log_warn(
                "segment pixel (%u,%u) = (%u,%u,%u), expected (%u,%u,%u)", x, y, pixel[0],
                pixel[1], pixel[2], expected[0], expected[1], expected[2]);
            return false;
        }
    }
    return true;
}



/**
 * Render four styled segments placed at chosen item rows, then apply ranged updates.
 *
 * Four horizontal butt-capped segments sit on pixel-row centres with widths 2, 4, 6 and 8 px and
 * distinct colors; every other item is an invisible zero-alpha point outside the view. If a
 * vertex read the wrong row, the first segment would become wide or the last thin, or a row
 * would take another row's color. A ranged update of the first width and the last color must
 * then change only those items.
 *
 * @param suite the active test suite
 * @param window_items storage window size, or 0 for the production window
 * @param item_count total item count
 * @param item_rows item index of each visible segment
 * @return 0 on success
 */
static int _app_segment_rows_run(
    TstContext* suite, uint32_t window_items, uint32_t item_count, const uint32_t item_rows[4])
{
    const uint32_t size = 64;
    const uint32_t rows[4] = {12, 25, 38, 51};
    float widths[4] = {2.0f, 4.0f, 6.0f, 8.0f};
    DvzColor colors[4] = {
        {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}};
    const DvzColor black = {0, 0, 0, 255};
    vec3* start = (vec3*)dvz_calloc(item_count, sizeof(vec3));
    vec3* end = (vec3*)dvz_calloc(item_count, sizeof(vec3));
    DvzColor* item_colors = (DvzColor*)dvz_calloc(item_count, sizeof(DvzColor));
    float* item_widths = (float*)dvz_calloc(item_count, sizeof(float));
    ANN(start);
    ANN(end);
    ANN(item_colors);
    ANN(item_widths);
    for (uint32_t i = 0; i < item_count; i++)
    {
        start[i][0] = 5.0f;
        end[i][0] = 5.0f;
    }
    for (uint32_t k = 0; k < 4; k++)
    {
        // Centre each segment on a pixel-row centre, from x = 8 to x = 56.
        uint32_t i = item_rows[k];
        _app_px_to_ndc(size, size, 8.0, rows[k] + 0.5, start[i]);
        _app_px_to_ndc(size, size, 56.0, rows[k] + 0.5, end[i]);
        item_colors[i] = colors[k];
        item_widths[i] = widths[k];
    }

    DvzScene* scene = dvz_scene();
    scene->test.storage_window_items = window_items;
    DvzFigure* figure = dvz_figure(scene, size, size, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));
    DvzVisual* visual = dvz_segment(scene, 0);
    ANN(visual);
    AT(dvz_visual_set_data(visual, "position_start", start, item_count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "position_end", end, item_count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", item_colors, item_count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", item_widths, item_count) == DVZ_OK);
    AT(dvz_segment_set_caps(visual, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    dvz_free(start);
    dvz_free(end);
    dvz_free(item_colors);
    dvz_free(item_widths);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, size, size);
    ANN(view);
    DvzCanvas* canvas = dvz_view_canvas(view);
    ANN(canvas);

    uint8_t* rgba = NULL;
    AT(_app_segment_capture(app, canvas, &rgba));
    for (uint32_t i = 0; i < 4; i++)
    {
        // Centre and both butt-capped ends.
        AT(_app_segment_pixel_is(rgba, 32, rows[i], colors[i]));
        AT(_app_segment_pixel_is(rgba, 10, rows[i], colors[i]));
        AT(_app_segment_pixel_is(rgba, 54, rows[i], colors[i]));
        AT(_app_segment_pixel_is(rgba, 5, rows[i], black));
        AT(_app_segment_pixel_is(rgba, 59, rows[i], black));
    }
    // Width per item, sampled 2 px inside or outside each edge: rows 3 px away miss the 2 px
    // segment, rows 4 px away miss the 4 px one, and the 6 and 8 px segments fill rows 1 and 2 px
    // away.
    AT(_app_segment_pixel_is(rgba, 32, rows[0] - 3, black));
    AT(_app_segment_pixel_is(rgba, 32, rows[0] + 3, black));
    AT(_app_segment_pixel_is(rgba, 32, rows[1] - 4, black));
    AT(_app_segment_pixel_is(rgba, 32, rows[1] + 4, black));
    AT(_app_segment_pixel_is(rgba, 32, rows[2] - 1, colors[2]));
    AT(_app_segment_pixel_is(rgba, 32, rows[2] + 1, colors[2]));
    AT(_app_segment_pixel_is(rgba, 32, rows[3] - 2, colors[3]));
    AT(_app_segment_pixel_is(rgba, 32, rows[3] + 2, colors[3]));
    dvz_free(rgba);

    // Ranged updates touch only the first width and the last color.
    float first_width = 6.0f;
    DvzColor last_color = {255, 0, 255, 255};
    AT(dvz_visual_set_data_range(visual, "stroke_width_px", item_rows[0], &first_width, 1) ==
       DVZ_OK);
    AT(dvz_visual_set_data_range(visual, "color", item_rows[3], &last_color, 1) == DVZ_OK);
    AT(_app_segment_capture(app, canvas, &rgba));
    AT(_app_segment_pixel_is(rgba, 32, rows[0] + 1, colors[0]));
    AT(_app_segment_pixel_is(rgba, 32, rows[0] - 1, colors[0]));
    AT(_app_segment_pixel_is(rgba, 32, rows[1], colors[1]));
    AT(_app_segment_pixel_is(rgba, 32, rows[1] + 4, black));
    AT(_app_segment_pixel_is(rgba, 32, rows[2], colors[2]));
    AT(_app_segment_pixel_is(rgba, 32, rows[3], last_color));
    AT(_app_segment_pixel_is(rgba, 32, rows[3] + 2, last_color));
    dvz_free(rgba);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify pulled segment quads render every item with its own color and width.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_segment_rows_keep_style(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    const uint32_t item_rows[4] = {0, 1, 2, 3};
    return _app_segment_rows_run(suite, 0, 4, item_rows);
}



/**
 * Verify pulled segment quads keep their rows across storage windows.
 *
 * A 64-item window puts the four styled segments at items 0, 63, 64 and 129: the last item of
 * window 0, the first of window 1 and the first of window 2. Each window binds its rows at its
 * own offset, so a window-local row or a repeated offset would draw the wrong style or nothing.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_segment_window_seams_keep_style(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    const uint32_t item_rows[4] = {0, 63, 64, 129};
    return _app_segment_rows_run(suite, 64, 130, item_rows);
}



/**
 * Project a scene clip position into top-left capture pixels.
 *
 * @param clip scene clip position with w > 0
 * @param width capture width
 * @param height capture height
 * @param out output pixel position
 */
static void _app_clip_to_px(const vec4 clip, uint32_t width, uint32_t height, vec2 out)
{
    out[0] = 0.5f * width * (1.0f + clip[0] / clip[3]);
    out[1] = 0.5f * height * (1.0f - clip[1] / clip[3]);
}



/**
 * Clip a scene clip segment against the near plane (z >= -w) and w > 0.
 *
 * This is the independent oracle of the visible centerline: a screen-space stroke is the
 * projection of this clipped segment, never of a vertex behind the camera.
 *
 * @param a segment start, replaced by the clipped start
 * @param b segment end, replaced by the clipped end
 * @return whether part of the segment is in front of the near plane
 */
static bool _app_clip_segment_near(vec4 a, vec4 b)
{
    const float eps = 1e-5f;
    for (uint32_t k = 0; k < 2; k++)
    {
        const float da = k == 0 ? a[2] + a[3] : a[3] - eps;
        const float db = k == 0 ? b[2] + b[3] : b[3] - eps;
        if (da < 0.0f && db < 0.0f)
            return false;
        if (da >= 0.0f && db >= 0.0f)
            continue;
        vec4 c = {0};
        glm_vec4_lerp(a, b, da / (da - db), c);
        if (da < 0.0f)
            glm_vec4_copy(c, a);
        else
            glm_vec4_copy(c, b);
    }
    return true;
}



/**
 * Edge distance of a tapered stroke body: the authored screen-space stroke model.
 *
 * @param a body start pixel
 * @param b body end pixel
 * @param wa width at the start
 * @param wb width at the end
 * @param x pixel center x
 * @param y pixel center y
 * @return signed distance to the body edge, or INFINITY outside the body's span
 */
static float _app_body_edge(const vec2 a, const vec2 b, float wa, float wb, float x, float y)
{
    const float dx = b[0] - a[0], dy = b[1] - a[1];
    const float length = hypotf(dx, dy);
    if (length <= 1e-6f)
        return INFINITY;
    const float along = ((x - a[0]) * dx + (y - a[1]) * dy) / length;
    if (along < 0.0f || along > length)
        return INFINITY;
    const float across = ((y - a[1]) * dx - (x - a[0]) * dy) / length;
    const float t = along / length;
    return fabsf(across) - 0.5f * (wa + (wb - wa) * t);
}



// Half width of the line antialiasing ramp, DVZ_STROKE_AA_HALF in stroke.glsl/stroke.wgsl.
#define APP_STROKE_AA_HALF 0.5f

/**
 * Antialiased coverage of an edge distance, as dvz_stroke_alpha() defines it.
 *
 * @param edge signed edge distance in pixels
 * @return coverage in [0, 1]
 */
static float _app_edge_coverage(float edge)
{
    float t = fminf(fmaxf((edge + APP_STROKE_AA_HALF) / (2.0f * APP_STROKE_AA_HALF), 0.0f), 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}



/**
 * Keep a tapered neighbour's join from removing coverage it does not replace.
 *
 * The audit counterexample: (28, 128) -> (128, 128) -> (128, 140) in pixels with widths 14, 14
 * and 1. At pixel center (123.5, 133.5) the incoming body covers fully (5.5 px from a 7 px half
 * width) while the tapered outgoing body reaches only about 4.0 px. Every pixel must keep at least
 * the coverage of the union of the authored tapered bodies, which every join only adds to, and no
 * ink may leave the join envelope.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_tapered_join_keeps_coverage(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const uint32_t size = 160;
    const double px[3][2] = {{28.0, 128.0}, {128.0, 128.0}, {128.0, 140.0}};
    const float widths[3] = {14.0f, 14.0f, 1.0f};
    vec3 positions[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
        _app_px_to_ndc(size, size, px[i][0], px[i][1], positions[i]);
    const DvzPathJoin joins[] = {DVZ_PATH_JOIN_ROUND, DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_BEVEL};
    for (uint32_t j = 0; j < 3; j++)
    {
        AppPathFixture fixture = {
            .width = size,
            .height = size,
            .point_count = 3,
            .positions = (const vec3*)positions,
            .widths = widths,
            .start_cap = DVZ_SEGMENT_CAP_BUTT,
            .end_cap = DVZ_SEGMENT_CAP_BUTT,
            .join = joins[j],
            .miter_limit = 4.0f,
            .alpha = 255,
            .sample_count = 1,
        };
        AppRgbaCapture capture = {0};
        vec4 clip[3] = {0};
        if (_app_capture_path_fixture(suite, &fixture, &capture, clip) != 0)
        {
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        vec2 q[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
        {
            _app_clip_to_px(clip[i], size, size, q[i]);
            // The default panel maps NDC to capture pixels as the fixture assumes.
            AT(fabsf(q[i][0] - (float)px[i][0]) < 1e-3f);
            AT(fabsf(q[i][1] - (float)px[i][1]) < 1e-3f);
        }

        const uint8_t red = _pixel_at(capture.rgba, size, size, 123, 133)[0];
        if (red < 250)
            log_warn("tapered join %d audit pixel (123.5,133.5) red %u", joins[j], red);
        AT(red >= 250);

        const float envelope = (joins[j] == DVZ_PATH_JOIN_MITER ? 4.0f : 1.0f) * 7.0f + 1.5f;
        for (uint32_t y = 0; y < size; y++)
        {
            for (uint32_t x = 0; x < size; x++)
            {
                const float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
                const float edge = fminf(
                    _app_body_edge(q[0], q[1], widths[0], widths[1], cx, cy),
                    _app_body_edge(q[1], q[2], widths[1], widths[2], cx, cy));
                const uint8_t value = _pixel_at(capture.rgba, size, size, x, y)[0];
                const float ideal = 255.0f * _app_edge_coverage(edge);
                if ((float)value + 6.0f < ideal)
                    log_warn(
                        "tapered join %d pixel (%u,%u) red %u below body union %.1f", joins[j], x,
                        y, value, ideal);
                AT((float)value + 6.0f >= ideal);
                if (value > 8)
                {
                    const bool body = edge < APP_STROKE_AA_HALF;
                    const bool join = hypotf(cx - q[1][0], cy - q[1][1]) <= envelope;
                    AT(body || join);
                }
            }
        }
        dvz_free(capture.rgba);
    }
    return 0;
}



/**
 * Return whether a pixel lies inside a triangle by at least margin pixels.
 *
 * @param a first vertex
 * @param b second vertex
 * @param c third vertex
 * @param x pixel center x
 * @param y pixel center y
 * @param margin required distance to every edge
 * @return whether the pixel is inside by the margin
 */
static bool
_app_inside_triangle(const vec2 a, const vec2 b, const vec2 c, float x, float y, float margin)
{
    const float* v[3] = {a, b, c};
    const float area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    const float orient = area >= 0.0f ? 1.0f : -1.0f;
    for (uint32_t k = 0; k < 3; k++)
    {
        const float* p = v[k];
        const float* r = v[(k + 1) % 3];
        const float ex = r[0] - p[0], ey = r[1] - p[1];
        const float length = hypotf(ex, ey);
        if (length <= 0.0f)
            return false;
        const float distance = orient * (ex * (y - p[1]) - ey * (x - p[0])) / length;
        if (distance < margin)
            return false;
    }
    return true;
}



/**
 * Visible miter triangle of a join: the two outer offset corners and the miter tip.
 *
 * Each segment's outer offset line is its side facing away from the other segment; the tip is
 * their intersection, so the triangle is the miter's analytic interior beyond the joint.
 *
 * @param q the three projected path points (incoming start, joint, outgoing end)
 * @param half half the stroke width
 * @param a output outer corner of the incoming segment
 * @param b output outer corner of the outgoing segment
 * @param tip output miter tip
 * @return whether the offset lines intersect
 */
static bool _app_miter_triangle(vec2 q[3], float half, vec2 a, vec2 b, vec2 tip)
{
    const double in_l = hypot(q[1][0] - q[0][0], q[1][1] - q[0][1]);
    const double out_l = hypot(q[2][0] - q[1][0], q[2][1] - q[1][1]);
    const double din[2] = {(q[1][0] - q[0][0]) / in_l, (q[1][1] - q[0][1]) / in_l};
    const double dout[2] = {(q[2][0] - q[1][0]) / out_l, (q[2][1] - q[1][1]) / out_l};
    double nin[2] = {-din[1], din[0]};
    double nout[2] = {-dout[1], dout[0]};
    if (nin[0] * dout[0] + nin[1] * dout[1] > 0.0)
    {
        nin[0] = -nin[0];
        nin[1] = -nin[1];
    }
    if (nout[0] * din[0] + nout[1] * din[1] < 0.0)
    {
        nout[0] = -nout[0];
        nout[1] = -nout[1];
    }
    const double ax = q[1][0] + half * nin[0], ay = q[1][1] + half * nin[1];
    const double bx = q[1][0] + half * nout[0], by = q[1][1] + half * nout[1];
    // a + s din = b + u dout.
    const double det = din[0] * (-dout[1]) - din[1] * (-dout[0]);
    if (det == 0.0)
        return false;
    const double t = ((bx - ax) * (-dout[1]) - (by - ay) * (-dout[0])) / det;
    a[0] = (float)ax;
    a[1] = (float)ay;
    b[0] = (float)bx;
    b[1] = (float)by;
    tip[0] = (float)(ax + t * din[0]);
    tip[1] = (float)(ay + t * din[1]);
    return true;
}



/**
 * Draw long finite miters of near reversals below the miter limit, and bevels above it.
 *
 * The joint sits at a pixel center, the incoming segment arrives from the left and the outgoing
 * segment returns to the left at a small angle eps. The miter ratio is 1 / sin(eps / 2), which
 * reaches 11459 at 179.99 degrees. The visible interior of the miter, right of the joint, is the
 * triangle between the two outer offset lines and their intersection; it is computed
 * analytically from the projected points. A bevel, or a miter beyond its limit, ends flat at the
 * joint. Turns bracket the former 1e-3 bisector threshold; an exact reversal stays flat for
 * miters and keeps its disk for round joins.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_near_reversal_miter_limit(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const uint32_t width = 160, height = 96;
    const double jx = 100.5, jy = 48.5, length = 80.0;
    const float widths[3] = {6.0f, 6.0f, 6.0f};
    const float half = 3.0f;
    // eps in radians: 179.99 degrees, then around the former bisector threshold of 1e-3.
    const double turns[] = {GLM_PI / 180.0 * 0.01, 2e-3, 1e-3, 5e-4};
    for (uint32_t t = 0; t < sizeof(turns) / sizeof(turns[0]); t++)
    {
        const double eps = turns[t];
        const double ratio = 1.0 / sin(0.5 * eps);
        vec3 positions[3] = {0};
        _app_px_to_ndc(width, height, jx - length, jy, positions[0]);
        _app_px_to_ndc(width, height, jx, jy, positions[1]);
        _app_px_to_ndc(
            width, height, jx - length * cos(eps), jy + length * sin(eps), positions[2]);
        // Allowed miter, miter beyond its limit, and the bevel control.
        const float limits[3] = {
            t == 0 ? 20000.0f : (float)(1.1 * ratio), t == 0 ? 10000.0f : (float)(0.9 * ratio),
            4.0f};
        const DvzPathJoin joins[3] = {
            DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_BEVEL};
        for (uint32_t c = 0; c < 3; c++)
        {
            AppPathFixture fixture = {
                .width = width,
                .height = height,
                .point_count = 3,
                .positions = (const vec3*)positions,
                .widths = widths,
                .start_cap = DVZ_SEGMENT_CAP_BUTT,
                .end_cap = DVZ_SEGMENT_CAP_BUTT,
                .join = joins[c],
                .miter_limit = limits[c],
                .alpha = 255,
                .sample_count = 1,
            };
            AppRgbaCapture capture = {0};
            vec4 clip[3] = {0};
            if (_app_capture_path_fixture(suite, &fixture, &capture, clip) != 0)
            {
                tst_skip(suite, "GPU context creation failed");
                return 0;
            }
            vec2 q[3] = {0};
            for (uint32_t i = 0; i < 3; i++)
                _app_clip_to_px(clip[i], width, height, q[i]);

            vec2 a = {0}, b = {0}, tip = {0};
            AT(_app_miter_triangle(q, half, a, b, tip));

            uint32_t inside = 0;
            for (uint32_t y = 47; y <= 49; y++)
            {
                for (uint32_t x = 102; x <= 110; x++)
                {
                    const float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
                    const uint8_t value = _pixel_at(capture.rgba, width, height, x, y)[0];
                    if (c == 0)
                    {
                        if (!_app_inside_triangle(a, b, tip, cx, cy, 1.5f))
                            continue;
                        inside++;
                        if (value < 230)
                            log_warn(
                                "near reversal eps %g limit %g pixel (%u,%u) red %u inside the "
                                "miter",
                                eps, limits[c], x, y, value);
                        AT(value >= 230);
                    }
                    else
                    {
                        if (value > 40)
                            log_warn(
                                "near reversal eps %g join %d limit %g pixel (%u,%u) red %u past "
                                "the bevel",
                                eps, joins[c], limits[c], x, y, value);
                        AT(value <= 40);
                    }
                }
            }
            if (c == 0)
                AT(inside >= 9);
            dvz_free(capture.rgba);
        }
    }

    // Exact reversal: miter and bevel end flat at the joint, round keeps its disk.
    vec3 reverse[3] = {0};
    _app_px_to_ndc(width, height, jx - length, jy, reverse[0]);
    _app_px_to_ndc(width, height, jx, jy, reverse[1]);
    _app_px_to_ndc(width, height, jx - 0.5 * length, jy, reverse[2]);
    const DvzPathJoin joins[3] = {DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_BEVEL, DVZ_PATH_JOIN_ROUND};
    for (uint32_t c = 0; c < 3; c++)
    {
        AppPathFixture fixture = {
            .width = width,
            .height = height,
            .point_count = 3,
            .positions = (const vec3*)reverse,
            .widths = widths,
            .start_cap = DVZ_SEGMENT_CAP_BUTT,
            .end_cap = DVZ_SEGMENT_CAP_BUTT,
            .join = joins[c],
            .miter_limit = 20000.0f,
            .alpha = 255,
            .sample_count = 1,
        };
        AppRgbaCapture capture = {0};
        AT(_app_capture_path_fixture(suite, &fixture, &capture, NULL) == 0);
        // The round disk of radius 3 has no coverage from pixel 104 (center 4 px away) on.
        const bool round = joins[c] == DVZ_PATH_JOIN_ROUND;
        if (round)
            AT(_pixel_at(capture.rgba, width, height, 101, 48)[0] >= 230);
        for (uint32_t x = round ? 105 : 103; x <= 110; x++)
            AT(_pixel_at(capture.rgba, width, height, x, 48)[0] <= 40);
        dvz_free(capture.rgba);
    }
    return 0;
}



/**
 * Apply authored alpha once at translated 90 and 120 degree joins, with and without MSAA.
 *
 * The joint moves by 0, 0.25 and 0.5 px, so at offset 0 the bisector of the 90 degree turn runs
 * through pixel centers, where the two segments' ownership decisions tie. Uniform and tapered
 * widths must neither exceed the single-layer red of a straight line (doubled alpha) nor leave a
 * seam along the inner bisector.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_join_alpha_at_pixel_centers(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const uint32_t size = 128;
    const float uniform[3] = {9.0f, 9.0f, 9.0f};
    const float tapered[3] = {10.0f, 8.0f, 6.0f};
    const float* width_sets[2] = {uniform, tapered};
    const DvzPathJoin joins[] = {DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_ROUND, DVZ_PATH_JOIN_BEVEL};
    const double angles[2] = {90.0, 120.0};
    const double offsets[3] = {0.0, 0.25, 0.5};
    const uint32_t samples[2] = {1, 4};
    for (uint32_t m = 0; m < 2; m++)
    {
        // Single layer: a straight line at the joint width.
        vec3 line[2] = {0};
        _app_px_to_ndc(size, size, 20.5, 64.5, line[0]);
        _app_px_to_ndc(size, size, 108.5, 64.5, line[1]);
        const float line_widths[2] = {9.0f, 9.0f};
        AppPathFixture base = {
            .width = size,
            .height = size,
            .point_count = 2,
            .positions = (const vec3*)line,
            .widths = line_widths,
            .start_cap = DVZ_SEGMENT_CAP_BUTT,
            .end_cap = DVZ_SEGMENT_CAP_BUTT,
            .join = DVZ_PATH_JOIN_MITER,
            .miter_limit = 4.0f,
            .alpha = 128,
            .sample_count = samples[m],
        };
        AppRgbaCapture baseline = {0};
        const int rc = _app_capture_path_fixture(suite, &base, &baseline, NULL);
        if (rc < 0)
        {
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        // A valid MSAA descriptor is mandatory here: the 4x pass must run, never skip.
        AT(rc == 0);
        const uint8_t single = _app_capture_max_red(&baseline);
        AT(single > 40);
        dvz_free(baseline.rgba);

        // MSAA runs the pixel-center offset and the half-pixel offset only.
        for (uint32_t c = 0; c < 36; c++)
        {
            const uint32_t j = c / 12, a = (c / 6) % 2, w = (c / 3) % 2, o = c % 3;
            if (samples[m] > 1 && o == 1)
                continue;
            const double jx = 60.5 + offsets[o], jy = 50.5 + offsets[o];
            const double rad = angles[a] * GLM_PI / 180.0;
            vec3 positions[3] = {0};
            _app_px_to_ndc(size, size, jx - 40.0, jy, positions[0]);
            _app_px_to_ndc(size, size, jx, jy, positions[1]);
            _app_px_to_ndc(size, size, jx + 40.0 * cos(rad), jy + 40.0 * sin(rad), positions[2]);
            AppPathFixture fixture = base;
            fixture.point_count = 3;
            fixture.positions = (const vec3*)positions;
            fixture.widths = width_sets[w];
            fixture.join = joins[j];
            AppRgbaCapture turn = {0};
            vec4 clip[3] = {0};
            AT(_app_capture_path_fixture(suite, &fixture, &turn, clip) == 0);
            vec2 q[3] = {0};
            for (uint32_t i = 0; i < 3; i++)
                _app_clip_to_px(clip[i], size, size, q[i]);

            // A tapered stroke is never more opaque than one layer of its widest part.
            const uint8_t peak = _app_capture_max_red(&turn);
            if (peak > single + 2)
                log_warn(
                    "join %d angle %g widths %u offset %g msaa %u red %u exceeds one layer %u",
                    joins[j], angles[a], w, offsets[o], samples[m], peak, single);
            AT(peak <= single + 2);

            // No seam along the inner bisector, where both bodies cover fully.
            const float in_l = hypotf(q[1][0] - q[0][0], q[1][1] - q[0][1]);
            const float out_l = hypotf(q[2][0] - q[1][0], q[2][1] - q[1][1]);
            float m_x = (q[1][0] - q[0][0]) / in_l - (q[2][0] - q[1][0]) / out_l;
            float m_y = (q[1][1] - q[0][1]) / in_l - (q[2][1] - q[1][1]) / out_l;
            const float m_l = hypotf(m_x, m_y);
            for (uint32_t step = 0; step <= 2; step++)
            {
                const uint32_t x = (uint32_t)(q[1][0] - step * m_x / m_l);
                const uint32_t y = (uint32_t)(q[1][1] - step * m_y / m_l);
                const uint8_t red = _pixel_at(turn.rgba, size, size, x, y)[0];
                if (red + 2 < single)
                    log_warn(
                        "join %d angle %g widths %u offset %g msaa %u inner pixel (%u,%u) red "
                        "%u below one layer %u",
                        joins[j], angles[a], w, offsets[o], samples[m], x, y, red, single);
                AT(red + 2 >= single);
            }
            dvz_free(turn.rgba);
        }
    }
    return 0;
}



/**
 * Join a segment to a neighbour that crosses the near plane, with unequal widths.
 *
 * The neighbour is clipped at the near plane before projection, so it ends flat inside the view
 * and never mirrors through the viewport center. The visible centerline oracle clips each segment
 * independently in clip space. Pixels deep inside either visible body must be fully covered, and
 * ink must stay within the stroke envelope of the visible centerline.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_join_near_plane_neighbour(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzCameraDesc camera = dvz_camera_desc();
    camera.projection.fov_y = GLM_PI_4f;
    camera.projection.near_clip = 0.1f;
    camera.projection.far_clip = 100.0f;
    // The second segment runs from the visible joint to behind the camera.
    vec3 positions[3] = {{-0.6f, -0.1f, 0.0f}, {0.1f, -0.1f, 0.0f}, {0.3f, 0.2f, 3.5f}};
    const float widths[3] = {12.0f, 6.0f, 6.0f};
    const uint32_t size = 96;
    const DvzPathJoin joins[] = {DVZ_PATH_JOIN_ROUND, DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_BEVEL};
    for (uint32_t j = 0; j < 3; j++)
    {
        AppPathFixture fixture = {
            .width = size,
            .height = size,
            .point_count = 3,
            .positions = (const vec3*)positions,
            .widths = widths,
            .start_cap = DVZ_SEGMENT_CAP_BUTT,
            .end_cap = DVZ_SEGMENT_CAP_BUTT,
            .join = joins[j],
            .miter_limit = 4.0f,
            .camera = &camera,
            .alpha = 255,
            .sample_count = 1,
        };
        AppRgbaCapture capture = {0};
        vec4 clip[3] = {0};
        if (_app_capture_path_fixture(suite, &fixture, &capture, clip) != 0)
        {
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        // The fixture really crosses the near plane, and only on its second segment.
        AT(clip[0][2] + clip[0][3] > 0.0f && clip[1][2] + clip[1][3] > 0.0f);
        AT(clip[2][2] + clip[2][3] < 0.0f);

        vec4 a0 = {0}, b0 = {0}, a1 = {0}, b1 = {0};
        glm_vec4_copy(clip[0], a0);
        glm_vec4_copy(clip[1], b0);
        glm_vec4_copy(clip[1], a1);
        glm_vec4_copy(clip[2], b1);
        AT(_app_clip_segment_near(a0, b0));
        AT(_app_clip_segment_near(a1, b1));
        vec2 s0[2] = {0}, s1[2] = {0};
        _app_clip_to_px(a0, size, size, s0[0]);
        _app_clip_to_px(b0, size, size, s0[1]);
        _app_clip_to_px(a1, size, size, s1[0]);
        _app_clip_to_px(b1, size, size, s1[1]);
        // The near-clipped end width is the authored end width: the stroke model tapers in screen
        // space between its frame endpoints.
        const float envelope = (joins[j] == DVZ_PATH_JOIN_MITER ? 4.0f : 1.0f) * 6.0f + 1.5f;
        uint32_t covered = 0;
        for (uint32_t y = 0; y < size; y++)
        {
            for (uint32_t x = 0; x < size; x++)
            {
                const float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
                const float edge = fminf(
                    _app_body_edge(s0[0], s0[1], widths[0], widths[1], cx, cy),
                    _app_body_edge(s1[0], s1[1], widths[1], widths[2], cx, cy));
                const uint8_t value = _pixel_at(capture.rgba, size, size, x, y)[0];
                if (edge <= -1.0f)
                {
                    covered++;
                    if (value < 250)
                        log_warn(
                            "near-plane join %d pixel (%u,%u) red %u inside a visible body",
                            joins[j], x, y, value);
                    AT(value >= 250);
                }
                if (value > 8)
                {
                    const float distance = fminf(
                        _app_path_segment_distance(s0[0], s0[1], cx, cy),
                        _app_path_segment_distance(s1[0], s1[1], cx, cy));
                    const bool body = distance <= 0.5f * widths[0] + 1.5f;
                    const bool join = hypotf(cx - s0[1][0], cy - s0[1][1]) <= envelope;
                    if (!body && !join)
                        log_warn(
                            "near-plane join %d pixel (%u,%u) red %u outside the visible "
                            "centerline envelope",
                            joins[j], x, y, value);
                    AT(body || join);
                }
            }
        }
        AT(covered > 0);
        dvz_free(capture.rgba);
    }
    return 0;
}



/**
 * Incoming half of a miter join, bounded by the bisector: joint, incoming outer corner and tip.
 *
 * The tip is the intersection of the incoming outer offset line with the bisector line through
 * the joint, independent of the outgoing width.
 *
 * @param q incoming start, joint and outgoing end, in pixels
 * @param half half the incoming stroke width
 * @param a output outer corner of the incoming segment at the joint
 * @param tip output tip on the bisector
 * @return whether the lines intersect
 */
static bool _app_incoming_half_miter(const double q[3][2], double half, vec2 a, vec2 tip)
{
    const double in_l = hypot(q[1][0] - q[0][0], q[1][1] - q[0][1]);
    const double out_l = hypot(q[2][0] - q[1][0], q[2][1] - q[1][1]);
    const double din[2] = {(q[1][0] - q[0][0]) / in_l, (q[1][1] - q[0][1]) / in_l};
    const double dout[2] = {(q[2][0] - q[1][0]) / out_l, (q[2][1] - q[1][1]) / out_l};
    double nin[2] = {-din[1], din[0]};
    if (nin[0] * dout[0] + nin[1] * dout[1] > 0.0)
    {
        nin[0] = -nin[0];
        nin[1] = -nin[1];
    }
    // Bisector line through the joint: direction din - dout.
    const double m[2] = {din[0] - dout[0], din[1] - dout[1]};
    const double ax = q[1][0] + half * nin[0], ay = q[1][1] + half * nin[1];
    // a + s din = joint + u m.
    const double det = din[0] * (-m[1]) - din[1] * (-m[0]);
    if (det == 0.0)
        return false;
    const double s = ((q[1][0] - ax) * (-m[1]) - (q[1][1] - ay) * (-m[0])) / det;
    a[0] = (float)ax;
    a[1] = (float)ay;
    tip[0] = (float)(ax + s * din[0]);
    tip[1] = (float)(ay + s * din[1]);
    return true;
}



/**
 * Preserve every boundary pixel when a fractional panel is presented from an owned allocation.
 *
 * @param suite active test context
 * @param item active case
 * @return zero on success
 */
static int test_app_offscreen_owned_raster_boundary(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    const struct { float x, size; uint32_t first, end; } cases[] = {
        {.49f, 10.02f, 0, 11}, {.5f, 10.2f, 1, 11}, {10.5f, 10.2f, 11, 21},
        {10.875f, .0625f, 11, 12}, {126.875f, .0625f, 127, 128}};
    for (uint32_t transparent = 0; transparent < 2; transparent++)
    for (uint32_t owned = 0; owned < 2; owned++)
    for (uint32_t ci = 0; ci < DVZ_ARRAY_COUNT(cases); ci++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
        DvzPanel* background = dvz_panel_full(figure);
        AT(dvz_panel_set_background_color(background, dvz_color_rgba(0, 255, 0, 255)) == DVZ_OK);
        DvzPanelDesc rect = {cases[ci].x / 128, cases[ci].x / 128,
                             cases[ci].size / 128, cases[ci].size / 128};
        DvzPanel* panel = dvz_panel(figure, &rect);
        ANN(panel);
        if (owned)
        {
            DvzMsaaDesc msaa = dvz_msaa_desc();
            msaa.enabled = true;
            msaa.sample_count = 4;
            msaa.alpha_to_coverage = false;
            AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
        }
        DvzVisual* quad = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        vec3 positions[6] = {{-1, -1, 0}, {1, -1, 0}, {-1, 1, 0},
                             {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
        DvzColor colors[6];
        for (uint32_t row = 0; row < 6; row++)
            colors[row] = dvz_color_rgba(255, 0, 0, 255);
        AT(dvz_visual_set_data(quad, "position", positions, 6) == DVZ_OK);
        AT(dvz_visual_set_data(quad, "color", colors, 6) == DVZ_OK);
        AT(dvz_visual_set_alpha_mode(quad, DVZ_ALPHA_OPAQUE) == DVZ_OK);
        DvzVisualAttachDesc attach = {
            DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .controller_mode = DVZ_CONTROLLER_FIXED};
        AT(dvz_panel_add_visual(panel, quad, &attach) == DVZ_OK);
        DvzApp* app = _app_test_create(suite, scene);
        if (app == NULL)
        {
            dvz_scene_destroy(scene);
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        DvzViewDesc desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
        desc.flags = transparent ? DVZ_VIEW_FLAGS_TRANSPARENT : 0;
        desc.size_width = desc.size_height = 128;
        DvzView* view = dvz_view(app, figure, &desc);
        ANN(view);
        dvz_app_run(app, 1);
        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(dvz_view_canvas(view), &width, &height, &rgba) == DVZ_OK);
        ANN(rgba);
        AT(width == 128 && height == 128);
        bool correct = true;
        for (uint32_t y = 0; correct && y < height; y++)
        for (uint32_t x = 0; correct && x < width; x++)
        {
            const bool inside = x >= cases[ci].first && x < cases[ci].end &&
                                y >= cases[ci].first && y < cases[ci].end;
            const uint8_t* pixel = _pixel_at(rgba, width, height, x, y);
            correct = inside ? pixel[0] >= 230 && pixel[1] < 10 && pixel[2] < 10
                             : pixel[0] < 10 && pixel[1] >= 230 && pixel[2] < 10;
            correct = correct && pixel[3] >= 230;
            if (!correct)
                log_warn("owned raster transparent=%u owned=%u case=%u pixel=(%u,%u): %u,%u,%u,%u",
                         transparent, owned, ci, x, y, pixel[0], pixel[1], pixel[2], pixel[3]);
        }
        dvz_free(rgba);
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        AT(correct);
    }
    return 0;
}



/**
 * Keep snapped-empty panels from aborting visible panels or the required figure clear.
 *
 * @param suite active test context
 * @param item active case
 * @return zero on success
 */
static int test_app_offscreen_empty_raster_panel(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    for (uint32_t mode = 0; mode < 12; mode++)
    {
        const bool transparent = mode >= 6;
        const uint32_t scenario = mode % 6;
        const bool bottom = scenario % 2 != 0;
        const bool only_empty = scenario >= 4;
        const bool empty_first = scenario < 2 || only_empty;
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 100, 100, 0);
        DvzPanel* visible = NULL;
        if (!empty_first)
            visible = dvz_panel(figure, &(DvzPanelDesc){0, 0, .5f, 1});
        DvzPanelDesc tiny_desc = bottom ? (DvzPanelDesc){0, .998f, 1, .001f}
                                       : (DvzPanelDesc){.998f, 0, .001f, 1};
        DvzPanel* tiny = dvz_panel(figure, &tiny_desc);
        ANN(tiny);
        AT(dvz_panel_set_background_color(tiny, dvz_color_rgba(255, 0, 0, 255)) == DVZ_OK);
        if (empty_first && !only_empty)
            visible = dvz_panel(figure, &(DvzPanelDesc){0, 0, .5f, 1});
        if (visible != NULL)
            AT(dvz_panel_set_background_color(visible, dvz_color_rgba(0, 0, 255, 255)) == DVZ_OK);
        DvzFigure* blank = dvz_figure(scene, 100, 100, 0);
        ANN(blank);
        // A valid normal render with fully clipped geometry is the independent clear reference.
        DvzPanel* blank_panel = dvz_panel(
            blank, &(DvzPanelDesc){0, 0, only_empty ? 1 : .5f, 1});
        if (!only_empty)
            AT(dvz_panel_set_background_color(blank_panel, dvz_color_rgba(0, 0, 255, 255)) == DVZ_OK);
        DvzVisual* clipped = dvz_point(scene, 0);
        vec3 clipped_position[1] = {{4, 4, 0}};
        DvzColor clipped_color[1] = {{255, 255, 255, 255}};
        float clipped_size[1] = {1};
        AT(dvz_visual_set_data(clipped, "position", clipped_position, 1) == DVZ_OK);
        AT(dvz_visual_set_data(clipped, "color", clipped_color, 1) == DVZ_OK);
        AT(dvz_visual_set_data(clipped, "size", clipped_size, 1) == DVZ_OK);
        DvzVisualAttachDesc fixed = {
            DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .controller_mode = DVZ_CONTROLLER_FIXED};
        AT(dvz_panel_add_visual(blank_panel, clipped, &fixed) == DVZ_OK);
        DvzApp* app = _app_test_create(suite, scene);
        if (app == NULL)
        {
            dvz_scene_destroy(scene);
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        DvzViewDesc desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
        desc.flags = transparent ? DVZ_VIEW_FLAGS_TRANSPARENT : 0;
        desc.size_width = desc.size_height = 100;
        DvzView* view = dvz_view(app, figure, &desc);
        ANN(view);
        DvzView* blank_view = dvz_view(app, blank, &desc);
        ANN(blank_view);
        dvz_app_run(app, 1);
        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(dvz_view_canvas(view), &width, &height, &rgba) == DVZ_OK);
        ANN(rgba);
        AT(width == 100 && height == 100);
        uint32_t blank_width = 0, blank_height = 0;
        uint8_t* reference = NULL;
        AT(dvz_canvas_capture_rgba(
               dvz_view_canvas(blank_view), &blank_width, &blank_height, &reference) == DVZ_OK);
        ANN(reference);
        AT(blank_width == width && blank_height == height);
        const uint8_t* clear_pixel = _pixel_at(reference, width, height, 99, 99);
        const uint8_t* outside = _pixel_at(rgba, width, height, 99, 99);
        // The global background depends on the composition route. Require a defined uniform
        // clear outside visible content, and compare the all-empty case to an ordinary clear.
        bool outside_ok = only_empty ? memcmp(outside, clear_pixel, 4) == 0
                                     : outside[0] < 230 && outside[1] < 230 && outside[2] < 230;
        for (uint32_t y = 0; y < height; y++)
            for (uint32_t x = only_empty ? 0 : 50; x < width; x++)
                outside_ok = outside_ok && memcmp(_pixel_at(rgba, width, height, x, y), outside, 4) == 0;
        AT(outside[3] == (transparent ? 0 : 255));
        const uint8_t* sentinel = _pixel_at(rgba, width, height, 25, 50);
        bool sentinel_ok = only_empty
            ? memcmp(rgba, reference, (size_t)width * height * 4) == 0
            : sentinel[0] == 0 && sentinel[1] == 0 && sentinel[2] == 255 && sentinel[3] == 255;
        if (!outside_ok || !sentinel_ok)
            log_warn("empty panel mode %u: outside=(%u,%u,%u,%u), clear=(%u,%u,%u,%u)",
                     mode, outside[0], outside[1], outside[2], outside[3],
                     clear_pixel[0], clear_pixel[1], clear_pixel[2], clear_pixel[3]);
        dvz_free(reference);
        dvz_free(rgba);
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        AT(outside_ok && sentinel_ok);
    }
    return 0;
}



/**
 * Keep path coverage in local pixels when its viewport has a framebuffer offset.
 *
 * @param suite active test suite
 * @param item active test item
 * @return zero on success
 */
int test_app_offscreen_path_raster_viewport_offset(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    // Integer and fractional panels, transparent output, MSAA, plot/target views and endpoint disks.
    for (uint32_t mode = 0; mode < 14; mode++)
    {
        const bool fractional = mode >= 10;
        const bool gaps = mode >= 7 && mode <= 9;
        const bool plot = mode == 3 || mode == 5 || mode == 6 || mode >= 12;
        const bool transparent = mode == 1 || mode == 5 || mode == 11 || mode == 13;
        const bool multisampled = mode == 2 || mode == 6;
        const uint32_t extent = plot ? (fractional ? 191 : 192)
                                     : mode == 4 ? 512 : fractional ? 255 : 256;
        const uint32_t inset = plot ? 32 : 0;
        DvzScene* scene = dvz_scene();
        const uint32_t figure_width = fractional ? 1024 : 512;
        const uint32_t origin_x = fractional ? 1 : 0;
        const uint32_t origin_y = fractional ? 1 : 0;
        const uint32_t offset_x = fractional ? 513 : 256;
        const uint32_t offset_y = fractional ? 1 : 256;
        DvzFigure* figure = dvz_figure(scene, figure_width, 512, 0);
        if (fractional)
        {
            // Paint this first: a regional clear rounded as origin + width would erase it.
            DvzPanel* sentinel = dvz_panel(
                figure, &(DvzPanelDesc){256.0f / 1024, 1.0f / 512, 1.0f / 1024, 255.0f / 512});
            ANN(sentinel);
            dvz_panel_set_background_color(sentinel, dvz_color_rgba(0, 255, 0, 255));
        }
        DvzPanelDesc origin_desc = fractional
            ? (DvzPanelDesc){.5f / 1024, .5f / 512, 255.8f / 1024, 255.8f / 512}
            : (DvzPanelDesc){0, 0, .5f, .5f};
        DvzPanelDesc offset_desc = fractional
            ? (DvzPanelDesc){512.5f / 1024, .5f / 512, 255.8f / 1024, 255.8f / 512}
            : (DvzPanelDesc){.5f, .5f, .5f, .5f};
        DvzPanel* origin = dvz_panel(figure, &origin_desc);
        DvzPanel* offset = dvz_panel(figure, &offset_desc);
        ANN(origin);
        ANN(offset);
        dvz_panel_set_background_color(origin, dvz_color_rgba(0, 0, 0, 255));
        dvz_panel_set_background_color(offset, dvz_color_rgba(0, 0, 0, 255));
        if (plot)
        {
            DvzPanelReserve reserve = {32, 32, 32, 32};
            AT(dvz_panel_set_reserve(origin, &reserve) == DVZ_OK);
            AT(dvz_panel_set_reserve(offset, &reserve) == DVZ_OK);
        }
        if (multisampled)
        {
            DvzMsaaDesc msaa = dvz_msaa_desc();
            msaa.enabled = true;
            msaa.sample_count = 4;
            msaa.alpha_to_coverage = false;
            AT(dvz_panel_set_msaa(origin, &msaa) == DVZ_OK);
            AT(dvz_panel_set_msaa(offset, &msaa) == DVZ_OK);
        }
        DvzVisual* path = dvz_path(scene, 0);
        ANN(path);
        const double pixels[3][2] = {{-10000, 127}, {-9000, 128.5}, {-10000, 130}};
        vec3 positions[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
            _app_px_to_ndc(extent, extent, pixels[i][0], pixels[i][1], positions[i]);
        DvzColor colors[3] = {{255, 0, 0, 255}, {255, 0, 0, 255}, {255, 0, 0, 255}};
        const float widths[3] = {40, 40, 40};
        AT(dvz_visual_set_data(path, "position", positions, 3) == DVZ_OK);
        AT(dvz_visual_set_data(path, "color", colors, 3) == DVZ_OK);
        AT(dvz_visual_set_data(path, "stroke_width_px", widths, 3) == DVZ_OK);
        AT(dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
        AT(dvz_path_set_join(path, DVZ_PATH_JOIN_MITER, 2000) == DVZ_OK);
        if (gaps)
            AT(dvz_path_set_endpoint_gaps(path, mode == 8 ? 0 : 10128, mode == 7 ? 0 : 10128) ==
               DVZ_OK);
        DvzVisualAttachDesc attach = {
            DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .controller_mode = DVZ_CONTROLLER_FIXED,
            .viewport_rect = plot        ? DVZ_VISUAL_VIEWPORT_PLOT
                             : mode == 4 ? DVZ_VISUAL_VIEWPORT_TARGET
                                         : DVZ_VISUAL_VIEWPORT_PANEL,
            .clip_rect = plot ? DVZ_VISUAL_CLIP_PLOT : DVZ_VISUAL_CLIP_PANEL};
        AT(dvz_panel_add_visual(origin, path, &attach) == DVZ_OK);
        DvzVisual* offset_path = path;
        if (mode == 4)
        {
            // TARGET spans the complete 512x512 attachment, rather than each 256x256 panel.
            // Translate the second authored shape in that global coordinate system.
            offset_path = dvz_path(scene, 0);
            ANN(offset_path);
            vec3 translated[3] = {0};
            for (uint32_t i = 0; i < 3; i++)
                _app_px_to_ndc(512, 512, pixels[i][0] + 256, pixels[i][1] + 256, translated[i]);
            AT(dvz_visual_set_data(offset_path, "position", translated, 3) == DVZ_OK);
            AT(dvz_visual_set_data(offset_path, "color", colors, 3) == DVZ_OK);
            AT(dvz_visual_set_data(offset_path, "stroke_width_px", widths, 3) == DVZ_OK);
            AT(dvz_path_set_caps(offset_path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) ==
               DVZ_OK);
            AT(dvz_path_set_join(offset_path, DVZ_PATH_JOIN_MITER, 2000) == DVZ_OK);
        }
        AT(dvz_panel_add_visual(offset, offset_path, &attach) == DVZ_OK);
        DvzApp* app = _app_test_create(suite, scene);
        if (app == NULL)
        {
            dvz_scene_destroy(scene);
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        DvzViewDesc view_desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
        view_desc.flags = transparent ? DVZ_VIEW_FLAGS_TRANSPARENT : 0;
        view_desc.size_width = figure_width;
        view_desc.size_height = 512;
        DvzView* view = dvz_view(app, figure, &view_desc);
        ANN(view);
        dvz_app_run(app, 1);
        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(dvz_view_canvas(view), &width, &height, &rgba) == DVZ_OK);
        ANN(rgba);
        AT(width == figure_width && height == 512);
        // These are interior and exterior geometric landmarks, away from antialiased edges.
        const uint32_t samples[][3] = {{128, 125, 1}, {128, 131, 1}, {8, 125, 1},
                                       {168, 131, 1}, {128, 110, 0}, {128, 146, 0}};
        const uint32_t gap_samples[][3] = {
            {126, 125, 0}, {131, 125, 1}, {126, 131, 0}, {131, 131, 1}};
        const uint32_t(*probes)[3] = gaps ? gap_samples : samples;
        const uint32_t probe_count =
            gaps ? DVZ_ARRAY_COUNT(gap_samples) : DVZ_ARRAY_COUNT(samples);
        for (uint32_t i = 0; i < probe_count; i++)
        {
            const uint8_t* a =
                _pixel_at(rgba, width, height, probes[i][0] + origin_x + inset, probes[i][1] + origin_y + inset);
            const uint8_t* b = _pixel_at(
                rgba, width, height, probes[i][0] + offset_x + inset, probes[i][1] + offset_y + inset);
            if (probes[i][2])
            {
                if (a[0] < 230 || a[1] >= 10 || a[2] >= 10 || b[0] < 230 || b[1] >= 10 ||
                    b[2] >= 10)
                    log_warn(
                        "path viewport mode %u sample %u origin=(%u,%u,%u) offset=(%u,%u,%u)",
                        mode, i, a[0], a[1], a[2], b[0], b[1], b[2]);
                AT(a[0] >= 230 && a[1] < 10 && a[2] < 10);
                AT(b[0] >= 230 && b[1] < 10 && b[2] < 10);
            }
            else
            {
                AT(a[0] < 10);
                AT(b[0] < 10);
            }
        }
        if (fractional)
        {
            const uint8_t* sentinel = _pixel_at(rgba, width, height, 256, 128);
            AT(sentinel[0] < 10 && sentinel[1] >= 230 && sentinel[2] < 10);
        }
        dvz_free(rgba);
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
    }
    return 0;
}


/**
 * Draw the visible tip of a long miter whose joint and segments lie far outside the view.
 *
 * Screen points A = (-10000, 127), J = (-9000, 128.5) and B = (-10000, 130) in a 256 px view,
 * width 40, miter limit 2000: the miter ratio is about 667, so the tip reaches x = 4333 and
 * crosses the view around y = 128.5, while both centrelines lie more than 8192 px away. Each
 * segment's frame must keep its whole footprint rather than a fixed margin. Pixels inside the
 * analytic miter triangle must be covered and pixels outside it must stay dark.
 *
 * The second variant repeats the joint row with another style: A, J, J, B with widths 40, 40,
 * 1, 1. Coincident rows keep their own styles, so the joint links the wide incoming segment to
 * a narrow outgoing one whose own frame (8192 px margin) rejects it whole. The narrow footprint
 * cannot hide the wide join: the incoming half of the miter, from the joint to the tip on the
 * bisector, must still cross the view. The narrow outgoing half ends about 333 px past the
 * joint, off view, so nothing may be drawn on the outgoing side of the bisector.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_far_joint_miter_reaches_view(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const uint32_t size = 256;
    const double px[4][2] = {
        {-10000.0, 127.0}, {-9000.0, 128.5}, {-9000.0, 128.5}, {-10000.0, 130.0}};
    for (uint32_t variant = 0; variant < 2; variant++)
    {
        const bool duplicate = variant == 1;
        const uint32_t count = duplicate ? 4 : 3;
        // Source rows: A, J, B, or A, J, J, B.
        const uint32_t rows[4] = {0, 1, duplicate ? 2 : 3, 3};
        const float widths[2][4] = {{40.0f, 40.0f, 40.0f, 0.0f}, {40.0f, 40.0f, 1.0f, 1.0f}};
        vec3 positions[4] = {0};
        for (uint32_t i = 0; i < count; i++)
            _app_px_to_ndc(size, size, px[rows[i]][0], px[rows[i]][1], positions[i]);
        AppPathFixture fixture = {
            .width = size,
            .height = size,
            .point_count = count,
            .positions = (const vec3*)positions,
            .widths = widths[variant],
            .start_cap = DVZ_SEGMENT_CAP_BUTT,
            .end_cap = DVZ_SEGMENT_CAP_BUTT,
            .join = DVZ_PATH_JOIN_MITER,
            .miter_limit = 2000.0f,
            .alpha = 255,
            .sample_count = 1,
        };
        AppRgbaCapture capture = {0};
        vec4 clip[4] = {0};
        if (_app_capture_path_fixture(suite, &fixture, &capture, clip) != 0)
        {
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        vec2 q[4] = {0};
        for (uint32_t i = 0; i < count; i++)
        {
            _app_clip_to_px(clip[i], size, size, q[i]);
            AT(fabsf(q[i][0] - (float)px[rows[i]][0]) < 1e-2f);
            AT(fabsf(q[i][1] - (float)px[rows[i]][1]) < 1e-3f);
        }
        // Incoming start, joint and outgoing end.
        vec2 abj[3] = {{q[0][0], q[0][1]}, {q[1][0], q[1][1]}, {q[count - 1][0], q[count - 1][1]}};
        vec2 a = {0}, b = {0}, tip = {0};
        AT(_app_miter_triangle(abj, 20.0f, a, b, tip));
        // The tip is beyond the view, so the triangle crosses it from side to side.
        AT(tip[0] > 4000.0f && tip[0] < 4700.0f);
        vec2 c0 = {a[0], a[1]}, c1 = {b[0], b[1]};
        if (duplicate)
        {
            // Only the wide incoming half: joint, incoming outer corner, tip on the bisector.
            const double qd[3][2] = {
                {abj[0][0], abj[0][1]}, {abj[1][0], abj[1][1]}, {abj[2][0], abj[2][1]}};
            vec2 half_tip = {0};
            AT(_app_incoming_half_miter(qd, 20.0, c0, half_tip));
            AT(fabsf(half_tip[0] - tip[0]) < 1.0f && fabsf(half_tip[1] - tip[1]) < 1e-2f);
            c1[0] = abj[1][0];
            c1[1] = abj[1][1];
            tip[0] = half_tip[0];
            tip[1] = half_tip[1];
        }

        uint32_t inside = 0, outside = 0;
        for (uint32_t y = 0; y < size; y++)
        {
            for (uint32_t x = 0; x < size; x++)
            {
                const float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
                const uint8_t value = _pixel_at(capture.rgba, size, size, x, y)[0];
                if (_app_inside_triangle(c0, c1, tip, cx, cy, 1.5f))
                {
                    inside++;
                    if (value < 230)
                        log_warn(
                            "far miter %u pixel (%u,%u) red %u inside the miter", variant, x, y,
                            value);
                    AT(value >= 230);
                }
                else if (!_app_inside_triangle(c0, c1, tip, cx, cy, -1.5f))
                {
                    outside++;
                    if (value > 40)
                        log_warn(
                            "far miter %u pixel (%u,%u) red %u outside the miter", variant, x, y,
                            value);
                    AT(value <= 40);
                }
            }
        }
        if (duplicate)
        {
            // Three rows of ink across the full width: y centres 124.5 to 126.5.
            AT(inside >= 3 * size);
            AT(outside > size * (size - 12));
        }
        else
        {
            // About 12 rows of ink across the full width, and dark elsewhere.
            AT(inside >= 8 * size);
            AT(outside > size * (size - 20));
        }
        dvz_free(capture.rgba);
    }
    return 0;
}



/**
 * Edge distance of a constant-width straight body from a to b at (x, y), or a large value
 * beyond its ends (double precision, independent of the shaders).
 *
 * @param a body start in pixels
 * @param b body end in pixels
 * @param width body width in pixels
 * @param x pixel centre x
 * @param y pixel centre y
 * @return distance to the body edge, negative inside
 */
static double
_app_far_body_edge(const double a[2], const double b[2], double width, double x, double y)
{
    const double dx = b[0] - a[0], dy = b[1] - a[1];
    const double length = hypot(dx, dy);
    const double along = ((x - a[0]) * dx + (y - a[1]) * dy) / length;
    if (along < 0.0 || along > length)
        return 1e9;
    const double across = ((x - a[0]) * -dy + (y - a[1]) * dx) / length;
    return fabs(across) - 0.5 * width;
}



/**
 * Apply ownership between two long linked bodies whose joint lies far outside the view.
 *
 * Both segments run about 10000 px from a joint at x = -9000 back across a 256 px view, so the
 * joint is far outside the view while both bodies overlap inside it. Three cases:
 *
 * - Duplicate rows A, J, J, B with widths 40, 40, 4, 4, miter limit 2000, alpha 128. The wide
 *   frame keeps the joint (footprint about 40000 px) and the narrow frame cuts it near
 *   x = -8192 (footprint about 4000 px). At (128.5, 142.5) both bodies cover fully; the pixel
 *   must show one layer of alpha, not two.
 * - The same rows lowered to y = 129 and B = (1000, 151.5), opaque. At (128.5, 149.5) the wide
 *   body has only a fringe (edge 0.5) and the narrow body covers fully; the wide fringe must not
 *   occlude the narrow stroke through the depth test.
 * - Three rows with uniform width 30 and miter limit 4 (bevel), alpha 128: both frames cut the
 *   joint (footprint 63 px, margin 8192 px), and both bodies still overlap in the view.
 *
 * The oracle is the union of the two bodies from the source points in double precision: every
 * pixel at least 1.5 px inside either body shows exactly one layer (the single-layer red of a
 * reference line, or full red when opaque), and every pixel at least 1.5 px outside both is dark.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_far_joint_bodies_share_ownership(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const uint32_t size = 256;
    // Single-layer reference: one straight width-40 line at alpha 128.
    vec3 line[2] = {0};
    _app_px_to_ndc(size, size, 20.5, 64.5, line[0]);
    _app_px_to_ndc(size, size, 236.5, 64.5, line[1]);
    const float line_widths[2] = {40.0f, 40.0f};
    AppPathFixture base = {
        .width = size,
        .height = size,
        .point_count = 2,
        .positions = (const vec3*)line,
        .widths = line_widths,
        .start_cap = DVZ_SEGMENT_CAP_BUTT,
        .end_cap = DVZ_SEGMENT_CAP_BUTT,
        .join = DVZ_PATH_JOIN_MITER,
        .miter_limit = 4.0f,
        .alpha = 128,
        .sample_count = 1,
    };
    AppRgbaCapture baseline = {0};
    if (_app_capture_path_fixture(suite, &base, &baseline, NULL) != 0)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    const uint8_t single = _app_capture_max_red(&baseline);
    dvz_free(baseline.rgba);
    // One layer of alpha 128 is far from both black and two layers.
    AT(single > 100 && single < 215);

    typedef struct
    {
        uint32_t count;
        double y_joint, y_far;
        float widths[4];
        float miter_limit;
        uint8_t alpha;
        double probe[2];
    } BodyCase;
    const BodyCase cases[3] = {
        {4, 128.5, 143.5, {40.0f, 40.0f, 4.0f, 4.0f}, 2000.0f, 128, {128.5, 142.5}},
        {4, 129.0, 151.5, {40.0f, 40.0f, 4.0f, 4.0f}, 2000.0f, 255, {128.5, 149.5}},
        {3, 128.5, 143.5, {30.0f, 30.0f, 30.0f, 0.0f}, 4.0f, 128, {128.5, 135.5}},
    };
    for (uint32_t c = 0; c < 3; c++)
    {
        const BodyCase* bc = &cases[c];
        const double a[2] = {1000.0, bc->y_joint};
        const double j[2] = {-9000.0, bc->y_joint};
        const double b[2] = {1000.0, bc->y_far};
        // A, J, (J,) B; the duplicate joint row carries the outgoing style.
        const double* rows[4] = {a, j, bc->count == 4 ? j : b, b};
        vec3 positions[4] = {0};
        for (uint32_t i = 0; i < bc->count; i++)
            _app_px_to_ndc(size, size, rows[i][0], rows[i][1], positions[i]);
        AppPathFixture fixture = base;
        fixture.point_count = bc->count;
        fixture.positions = (const vec3*)positions;
        fixture.widths = bc->widths;
        fixture.miter_limit = bc->miter_limit;
        fixture.alpha = bc->alpha;
        AppRgbaCapture capture = {0};
        vec4 clip[4] = {0};
        AT(_app_capture_path_fixture(suite, &fixture, &capture, clip) == 0);
        for (uint32_t i = 0; i < bc->count; i++)
        {
            vec2 q = {0};
            _app_clip_to_px(clip[i], size, size, q);
            AT(fabsf(q[0] - (float)rows[i][0]) < 1e-2f);
            AT(fabsf(q[1] - (float)rows[i][1]) < 1e-3f);
        }
        const double w_in = bc->widths[0];
        const double w_out = bc->widths[bc->count - 1];
        const bool opaque = bc->alpha == 255;

        uint32_t deep = 0, dark = 0;
        for (uint32_t y = 0; y < size; y++)
        {
            for (uint32_t x = 0; x < size; x++)
            {
                const double cx = x + 0.5, cy = y + 0.5;
                const double e_in = _app_far_body_edge(a, j, w_in, cx, cy);
                const double e_out = _app_far_body_edge(j, b, w_out, cx, cy);
                const uint8_t red = _pixel_at(capture.rgba, size, size, x, y)[0];
                if (fmin(e_in, e_out) <= -1.5)
                {
                    deep++;
                    const bool ok = opaque ? red >= 230 : abs((int)red - (int)single) <= 3;
                    if (!ok)
                        log_warn(
                            "far bodies case %u pixel (%u,%u) red %u, one layer %u (edges %.2f "
                            "%.2f)",
                            c, x, y, red, opaque ? 255 : single, e_in, e_out);
                    AT(ok);
                }
                else if (e_in >= 1.5 && e_out >= 1.5)
                {
                    dark++;
                    if (red > 4)
                        log_warn("far bodies case %u pixel (%u,%u) red %u outside", c, x, y, red);
                    AT(red <= 4);
                }
            }
        }
        // The probe pixel named in the case description is deep inside the narrow body.
        AT(_app_far_body_edge(j, b, w_out, bc->probe[0], bc->probe[1]) <= -1.5);
        // Both bodies cross the whole view: at least 20 deep rows and 150 dark rows.
        AT(deep > 20 * size);
        AT(dark > 150 * size);
        dvz_free(capture.rgba);
    }
    return 0;
}



/**
 * Add one opaque path with per-point widths to a panel for the depth-ownership tests.
 *
 * @param scene the scene
 * @param panel the panel
 * @param positions point positions
 * @param widths point widths in pixels
 * @param count point count, at most 4
 * @param color uniform path color
 * @return 0 on success
 */
static int _app_add_depth_path(
    DvzScene* scene, DvzPanel* panel, const vec3* positions, const float* widths, uint32_t count,
    DvzColor color)
{
    DvzVisual* visual = dvz_path(scene, 0);
    ANN(visual);
    const DvzColor colors[4] = {color, color, color, color};
    AT(count <= 4);
    AT(dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_OPAQUE) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "position", positions, count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", colors, count) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, count) == DVZ_OK);
    AT(dvz_path_set_caps(visual, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
    AT(dvz_path_set_join(visual, DVZ_PATH_JOIN_MITER, 2000.0f) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    return 0;
}



/**
 * Discard the near wide fringe by ownership so the far narrow stroke wins the depth test.
 *
 * Geometry of case 1 of test_app_offscreen_path_far_joint_bodies_share_ownership shifted down a
 * quarter pixel (screen A = (1000, 129.25), J = (-9000, 129.25), J, B = (1000, 151.5), widths 40,
 * 40, 4, 4, miter limit 2000, butt caps, 256 px view, opaque), but at distinct depths. The shift
 * puts the wide body's fringe row inside the one-pixel antialiasing ramp: unshifted, every fringe
 * pixel centre lies exactly half a pixel outside the edge, with zero coverage, and the near
 * fringe would be discarded without any ownership test. An orthographic camera at
 * z = 3 looking at the origin, height 2, maps world xy to NDC unchanged; A sits at z = 1 (near),
 * both joint rows at z = 0 and B at z = -1 (far), so the duplicate joint rows stay identical. At
 * pixel (128.5, 149.5) the wide segment is near with only a fringe (edge 0.25, coverage 0.15625)
 * and the narrow segment is far with full coverage. The fringe would write its nearer depth and
 * hide the narrow stroke; ownership must discard it so the narrow stroke shows full red.
 *
 * The test checks, in order:
 * - the emitted GLSL and WGSL path pipelines test and write depth with a less-than compare;
 * - the actual panel MVP keeps the screen points and gives the device depths expected from the
 *   orthographic camera (A < J < B), and at the probe the wide body is nearer than the narrow one
 *   by linear interpolation along each segment (exact for w = 1);
 * - the linked path shows one opaque layer wherever either body covers, dark elsewhere, and full
 *   red at the probe;
 * - positive control: the two segments as separate visuals, wide first, have no ownership, and
 *   the near fringe must then hide the far narrow stroke at the probe. Opaque visuals draw in add
 *   order, so without a working depth test and write the narrow stroke would paint over it.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_far_joint_depth_ownership(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const uint32_t size = 256;
    const double a[2] = {1000.0, 129.25};
    const double j[2] = {-9000.0, 129.25};
    const double b[2] = {1000.0, 151.5};
    const double probe[2] = {128.5, 149.5};
    const DvzColor path_color = dvz_color_rgba(255, 0, 0, 255);
    // Camera-space depth (distance from the eye) of each row and the orthographic clip planes.
    const double eye_z = 3.0, near_clip = 0.1, far_clip = 10.0;
    const double world_z[4] = {1.0, 0.0, 0.0, -1.0};
    const double* rows[4] = {a, j, j, b};
    vec3 positions[4] = {0};
    for (uint32_t i = 0; i < 4; i++)
    {
        _app_px_to_ndc(size, size, rows[i][0], rows[i][1], positions[i]);
        positions[i][2] = (float)world_z[i];
    }
    AT(memcmp(positions[1], positions[2], sizeof(vec3)) == 0);
    const float widths[4] = {40.0f, 40.0f, 4.0f, 4.0f};
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[0] = 0.0f;
    camera.view.eye[1] = 0.0f;
    camera.view.eye[2] = (float)eye_z;
    camera.view.target[0] = camera.view.target[1] = camera.view.target[2] = 0.0f;
    camera.view.up[0] = 0.0f;
    camera.view.up[1] = 1.0f;
    camera.view.up[2] = 0.0f;
    camera.projection.type = DVZ_CAMERA_ORTHOGRAPHIC;
    camera.projection.ortho_height = 2.0f;
    camera.projection.near_clip = (float)near_clip;
    camera.projection.far_clip = (float)far_clip;

    // 1. The emitted path pipelines test and write depth.
    for (uint32_t format = 0; format < 2; format++)
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, size, size, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        ANN(panel);
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        AT(_app_add_depth_path(
               scene, panel, (const vec3*)positions, widths, 4, path_color) == 0);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
        emit_cfg.shader_format =
            format == 0 ? DVZ_SCENE_SHADER_FORMAT_GLSL : DVZ_SCENE_SHADER_FORMAT_WGSL;
        caps.shader_format_wgsl = format == 1;
        DvzDrp2CommandStream* stream =
            _test_scene_emit_stream_ex(figure, &caps, &report, &emit_cfg);
        ANN(stream);
        AT(dvz_diagnostic_report_count(&report) == 0);
        uint32_t path_pipelines = 0;
        for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
        {
            const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
            if (cmd->type != DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
                continue;
            const char* label = dvz_drp2_stream_label(stream, cmd->u.create_render_pipeline.id);
            if (label == NULL ||
                strstr(label, format == 0 ? "_pipe_pathg" : "_pipe_pathw") != label)
                continue;
            path_pipelines++;
            AT(cmd->u.create_render_pipeline.has_depth_attachment);
            AT(cmd->u.create_render_pipeline.depth_write_enabled);
            AT(cmd->u.create_render_pipeline.depth_compare_op == DVZ_COMPARE_OP_LESS ||
               cmd->u.create_render_pipeline.depth_compare_op == DVZ_COMPARE_OP_LESS_OR_EQUAL);
        }
        AT(path_pipelines >= 1);
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }

    // 2. Render the linked path; check the actual MVP and the expected depth order.
    AppPathFixture fixture = {
        .width = size,
        .height = size,
        .point_count = 4,
        .positions = (const vec3*)positions,
        .widths = widths,
        .start_cap = DVZ_SEGMENT_CAP_BUTT,
        .end_cap = DVZ_SEGMENT_CAP_BUTT,
        .join = DVZ_PATH_JOIN_MITER,
        .miter_limit = 2000.0f,
        .camera = &camera,
        .alpha = 255,
        .sample_count = 1,
    };
    AppRgbaCapture capture = {0};
    vec4 clip[4] = {0};
    if (_app_capture_path_fixture(suite, &fixture, &capture, clip) != 0)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    double depth[4] = {0};
    for (uint32_t i = 0; i < 4; i++)
    {
        vec2 q = {0};
        _app_clip_to_px(clip[i], size, size, q);
        AT(fabsf(q[0] - (float)rows[i][0]) < 1e-2f);
        AT(fabsf(q[1] - (float)rows[i][1]) < 1e-3f);
        AT(fabsf(clip[i][3] - 1.0f) < 1e-6f);
        // Device depth after the scene clip conversion z' = (z + w) / 2.
        depth[i] = 0.5 * (clip[i][2] / clip[i][3] + 1.0);
        // Independent orthographic expectation from the camera-space distance.
        const double expected = (eye_z - world_z[i] - near_clip) / (far_clip - near_clip);
        if (fabs(depth[i] - expected) > 1e-5)
            log_warn("depth row %u: %.6f, expected %.6f", i, depth[i], expected);
        AT(fabs(depth[i] - expected) < 1e-5);
    }
    AT(depth[0] < depth[1] && depth[1] == depth[2] && depth[2] < depth[3]);
    // Depth at the probe column along each segment (w = 1: linear in screen space).
    const double t_wide = (probe[0] - a[0]) / (j[0] - a[0]);
    const double t_narrow = (probe[0] - j[0]) / (b[0] - j[0]);
    const double depth_wide = depth[0] + t_wide * (depth[1] - depth[0]);
    const double depth_narrow = depth[2] + t_narrow * (depth[3] - depth[2]);
    AT(depth_wide + 0.1 < depth_narrow);
    // The probe is a fringe of the wide body and inside the narrow body.
    const double e_wide_probe = _app_far_body_edge(a, j, 40.0, probe[0], probe[1]);
    const double e_narrow_probe = _app_far_body_edge(j, b, 4.0, probe[0], probe[1]);
    // A genuine fringe: partial coverage, strictly inside the antialiasing ramp.
    AT(e_wide_probe > 0.0 && e_wide_probe < APP_STROKE_AA_HALF);
    AT(_app_edge_coverage((float)e_wide_probe) > 0.1f);
    AT(e_narrow_probe <= -1.5);

    uint32_t deep = 0, dark = 0;
    for (uint32_t y = 0; y < size; y++)
    {
        for (uint32_t x = 0; x < size; x++)
        {
            const double cx = x + 0.5, cy = y + 0.5;
            const double e_in = _app_far_body_edge(a, j, 40.0, cx, cy);
            const double e_out = _app_far_body_edge(j, b, 4.0, cx, cy);
            const uint8_t red = _pixel_at(capture.rgba, size, size, x, y)[0];
            if (fmin(e_in, e_out) <= -1.5)
            {
                deep++;
                if (red < 230)
                    log_warn(
                        "depth ownership pixel (%u,%u) red %u (edges %.2f %.2f)", x, y, red, e_in,
                        e_out);
                AT(red >= 230);
            }
            else if (e_in >= 1.5 && e_out >= 1.5)
            {
                dark++;
                AT(red <= 4);
            }
        }
    }
    AT(deep > 20 * size);
    AT(dark > 150 * size);
    const uint8_t linked_probe = _pixel_at(capture.rgba, size, size, 128, 149)[0];
    log_info("depth ownership probe red %u (linked)", linked_probe);
    AT(linked_probe >= 230);
    dvz_free(capture.rgba);

    // 3. Positive control: the same segments as two visuals, wide (near) added first.
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, size, size, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        ANN(panel);
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));
        const float wide_widths[2] = {40.0f, 40.0f};
        const float narrow_widths[2] = {4.0f, 4.0f};
        AT(_app_add_depth_path(
               scene, panel, (const vec3*)&positions[0], wide_widths, 2, path_color) == 0);
        AT(_app_add_depth_path(
               scene, panel, (const vec3*)&positions[2], narrow_widths, 2, path_color) == 0);
        DvzApp* app = _app_test_create(suite, scene);
        if (app == NULL)
        {
            dvz_scene_destroy(scene);
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        DvzView* view = dvz_view_offscreen(app, figure, size, size);
        ANN(view);
        DvzCanvas* canvas = dvz_view_canvas(view);
        ANN(canvas);
        dvz_app_run(app, 1);
        AppRgbaCapture control = {0};
        AT(dvz_canvas_capture_rgba(canvas, &control.width, &control.height, &control.rgba) ==
           DVZ_OK);
        ANN(control.rgba);
        AT(control.width == size && control.height == size);
        const uint8_t occluded = _pixel_at(control.rgba, size, size, 128, 149)[0];
        // Beside the probe, below the wide fringe (wide edge 1.25), the narrow stroke shows.
        const uint8_t visible = _pixel_at(control.rgba, size, size, 128, 150)[0];
        log_info("depth control probe red %u, unoccluded neighbour red %u", occluded, visible);
        AT(_app_far_body_edge(a, j, 40.0, 128.5, 150.5) >= 1.0);
        AT(_app_far_body_edge(j, b, 4.0, 128.5, 150.5) <= -1.0);
        AT(visible >= 230);
        AT(occluded <= 200);
        dvz_free(control.rgba);
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
    }
    return 0;
}



// Rows probed by the fringe test: the near stroke's main row, its faint row, and far-only ink.
enum
{
    APP_FRINGE_MAIN,
    APP_FRINGE_FAINT,
    APP_FRINGE_FAR_ONLY,
    APP_FRINGE_ROWS
};

#define APP_FRINGE_NEAR_WIDTH 0.694f
#define APP_FRINGE_NEAR_Y     64.25f



/**
 * Capture a thin green near path over a wide red far path and read their linear contributions.
 *
 * @param suite the test suite
 * @param multisampled whether the panel uses 4x MSAA
 * @param far_first whether the far path is added, and so drawn, first
 * @param ink output linear {near, far} contribution of every probed row
 * @return 0 on success, -1 when setup is unavailable, 1 on failure
 */
static int _app_capture_depth_fringe(
    TstContext* suite, bool multisampled, bool far_first, float ink[APP_FRINGE_ROWS][2])
{
    const uint32_t size = 128;
    const uint32_t rows[APP_FRINGE_ROWS] = {64, 63, 60};
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, size, size, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    // Orthographic view from z = 3 that keeps world xy as NDC; larger z is nearer.
    DvzCameraDesc camera = dvz_camera_desc();
    glm_vec3_copy((vec3){0.0f, 0.0f, 3.0f}, camera.view.eye);
    glm_vec3_copy((vec3){0.0f, 0.0f, 0.0f}, camera.view.target);
    glm_vec3_copy((vec3){0.0f, 1.0f, 0.0f}, camera.view.up);
    camera.projection.type = DVZ_CAMERA_ORTHOGRAPHIC;
    camera.projection.ortho_height = 2.0f;
    camera.projection.near_clip = 0.1f;
    camera.projection.far_clip = 10.0f;
    AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));
    if (multisampled)
    {
        DvzMsaaDesc msaa = dvz_msaa_desc();
        msaa.enabled = true;
        msaa.sample_count = 4;
        msaa.alpha_to_coverage = false;
        AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
    }

    for (uint32_t i = 0; i < 2; i++)
    {
        const bool is_far = (i == 0) == far_first;
        const double y = is_far ? 64.5 : (double)APP_FRINGE_NEAR_Y;
        const float width = is_far ? 20.0f : APP_FRINGE_NEAR_WIDTH;
        const float widths[2] = {width, width};
        vec3 positions[2] = {0};
        _app_px_to_ndc(size, size, 16.0, y, positions[0]);
        _app_px_to_ndc(size, size, 112.0, y, positions[1]);
        positions[0][2] = positions[1][2] = is_far ? -0.5f : 0.5f;
        const DvzColor color =
            is_far ? dvz_color_rgba(255, 0, 0, 255) : dvz_color_rgba(0, 255, 0, 255);
        AT(_app_add_depth_path(scene, panel, (const vec3*)positions, widths, 2, color) == 0);
    }

    TstScientificCapture capture = _test_scientific_capture(suite, scene, figure, size, size, 1);
    dvz_scene_destroy(scene);
    if (capture.skipped)
        return -1;
    const bool valid = capture.rgba != NULL && capture.width == size && capture.height == size;
    for (uint32_t i = 0; valid && i < APP_FRINGE_ROWS; i++)
    {
        const uint8_t* pixel = _pixel_at(capture.rgba, size, size, size / 2, rows[i]);
        const DvzColorf linear =
            dvz_color_to_linear(dvz_color_rgba(pixel[0], pixel[1], pixel[2], 255));
        ink[i][0] = linear.g;
        ink[i][1] = linear.r;
        log_info(
            "depth fringe %s %s row %u: near %.3f far %.3f", multisampled ? "4x" : "1x",
            far_first ? "far first" : "near first", rows[i], ink[i][0], ink[i][1]);
    }
    _test_scientific_capture_release(&capture);
    return valid ? 0 : 1;
}



/**
 * Keep a far stroke visible around the partial coverage of an independent near stroke.
 *
 * Two opaque paths at distinct depths, with no shared ownership: a green near stroke 0.694 px wide
 * centred at y = 64.25, over a red far stroke 20 px wide that fully covers every probed row. Rows
 * 64 and 63 hold the near stroke's main and faint coverage. Red plus green below one, in linear
 * light, is black background leaking through.
 *
 * - 1x, near first: the near stroke writes depth over its whole footprint, so it hides the far
 *   stroke and the background shows through its partial coverage. This is the existing contract.
 * - 1x, far first: the near stroke blends over the far one and nothing leaks.
 * - 4x with sampleRateShading: only the samples the near stroke reaches write its depth, so the
 *   far stroke fills the others in either order. The four standard sample rows lie at 1/8, 3/8,
 *   5/8 and 7/8 of the pixel. With a half-pixel filter, the near-first leak is about 0.15 in both
 *   rows, against 0.41 and 0.89 when the pixel is shaded once.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_path_depth_fringe_msaa(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const float max_leak = 60.0f / 255.0f;
    float ink[2][APP_FRINGE_ROWS][2] = {0};

    // 1. Single-sample contract, in both orders.
    for (uint32_t order = 0; order < 2; order++)
    {
        const bool far_first = order == 1;
        const int rc = _app_capture_depth_fringe(suite, false, far_first, ink[order]);
        if (rc < 0)
        {
            tst_skip(suite, "GPU context creation failed");
            return 0;
        }
        AT(rc == 0);
        AT(ink[order][APP_FRINGE_FAR_ONLY][0] < 0.02f);
        AT(ink[order][APP_FRINGE_FAR_ONLY][1] > 0.98f);
        for (uint32_t row = APP_FRINGE_MAIN; row <= APP_FRINGE_FAINT; row++)
        {
            // Strokes under one pixel are shaded one pixel wide and scaled by their width.
            const float center = row == APP_FRINGE_MAIN ? 64.5f : 63.5f;
            const float expected = APP_FRINGE_NEAR_WIDTH *
                                   _app_edge_coverage(fabsf(center - APP_FRINGE_NEAR_Y) - 0.5f);
            AT(fabsf(ink[order][row][0] - expected) < 0.03f);
            AT(fabsf(ink[order][row][1] - (far_first ? 1.0f - expected : 0.0f)) < 0.03f);
        }
    }

    // 2. Check both draw orders on the same device as the single-sample control.
    if (!_test_scientific_sample_shading(suite))
        return 0;
    for (uint32_t order = 0; order < 2; order++)
    {
        AT(_app_capture_depth_fringe(suite, true, order == 1, ink[order]) == 0);
        const float* main_row = ink[order][APP_FRINGE_MAIN];
        const float* faint_row = ink[order][APP_FRINGE_FAINT];
        AT(ink[order][APP_FRINGE_FAR_ONLY][0] < 0.02f);
        AT(ink[order][APP_FRINGE_FAR_ONLY][1] > 0.98f);
        // The near stroke keeps its ink: one main row, and its width summed across the stroke.
        AT(main_row[0] > 0.45f);
        AT(fabsf(main_row[0] + faint_row[0] - APP_FRINGE_NEAR_WIDTH) < 0.1f);
        // The far stroke survives around it, without leaking more background than allowed.
        AT(main_row[1] > 0.15f);
        AT(faint_row[1] > 0.6f);
        const float leak_limit = order == 1 ? 0.03f : max_leak;
        AT(1.0f - main_row[0] - main_row[1] < leak_limit);
        AT(1.0f - faint_row[0] - faint_row[1] < leak_limit);
    }
    return 0;
}



/**
 * Count red-dominant captured pixels.
 *
 * @param rgba captured RGBA8 pixels
 * @param pixel_count number of pixels
 * @return red-dominant pixel count
 */
static void _app_red_dominant_pixel_stats(
    const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t* out_count,
    uint64_t* out_signature)
{
    ANN(rgba);
    ANN(out_count);
    ANN(out_signature);
    uint32_t count = 0;
    uint64_t signature = 0;
    for (uint32_t y = 0; y < height; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            const uint32_t i = y * width + x;
            const uint8_t* px = &rgba[4 * i];
            if (px[0] > 80 && px[0] > px[1] + 40 && px[0] > px[2] + 40)
            {
                count++;
                signature +=
                    (uint64_t)(x + 1u) * 1315423911ull + (uint64_t)(y + 1u) * 2654435761ull;
            }
        }
    }
    *out_count = count;
    *out_signature = signature;
}



/**
 * Render one sharp path join and count its red pixels.
 *
 * @param suite the test suite
 * @param join path join mode
 * @param out_count output red-dominant pixel count
 * @return 0 on success, -1 on skipped GPU setup
 */
static int _app_render_path_join_stats(
    TstContext* suite, DvzPathJoin join, uint32_t* out_count, uint64_t* out_signature)
{
    ANN(suite);
    ANN(out_count);
    ANN(out_signature);
    *out_count = 0;
    *out_signature = 0;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzVisual* visual = dvz_path(scene, 0);
    AT(visual != NULL);
    vec3 positions[5] = {
        {-0.82f, -0.56f, 0.0f}, {-0.30f, 0.48f, 0.0f}, {0.0f, -0.54f, 0.0f},
        {0.30f, 0.48f, 0.0f},   {0.82f, -0.56f, 0.0f},
    };
    DvzColor colors[5] = {
        {255, 0, 0, 255}, {255, 0, 0, 255}, {255, 0, 0, 255}, {255, 0, 0, 255}, {255, 0, 0, 255},
    };
    float widths[5] = {26.0f, 26.0f, 26.0f, 26.0f, 26.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 5) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 5) == 0);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, 5) == 0);
    const float miter_limit = join == DVZ_PATH_JOIN_MITER ? 20.0f : 4.0f;
    AT(dvz_path_set_join(visual, join, miter_limit) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        dvz_scene_destroy(scene);
        return -1;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 128, 128);
    AT(win != NULL);
    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 128);
    AT(height == 128);
    _app_red_dominant_pixel_stats(rgba, width, height, out_count, out_signature);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure path join modes have distinct stable silhouettes.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_path_join_modes_are_ordered(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    uint32_t miter_count = 0;
    uint32_t round_count = 0;
    uint32_t bevel_count = 0;
    uint64_t miter_sig = 0;
    uint64_t round_sig = 0;
    uint64_t bevel_sig = 0;
    if (_app_render_path_join_stats(suite, DVZ_PATH_JOIN_MITER, &miter_count, &miter_sig) != 0 ||
        _app_render_path_join_stats(suite, DVZ_PATH_JOIN_ROUND, &round_count, &round_sig) != 0 ||
        _app_render_path_join_stats(suite, DVZ_PATH_JOIN_BEVEL, &bevel_count, &bevel_sig) != 0)
    {
        log_warn("path join mode silhouette test skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    AT(miter_count > 0);
    AT(round_count > 0);
    AT(bevel_count > 0);
    AT(miter_count != round_count || miter_sig != round_sig);
    AT(miter_count != bevel_count || miter_sig != bevel_sig);
    AT(round_count != bevel_count || round_sig != bevel_sig);
    return 0;
}


/**
 * Count red-dominant pixels in a square capture neighborhood.
 *
 * @param rgba captured RGBA8 pixels
 * @param width capture width
 * @param height capture height
 * @param cx center x pixel coordinate
 * @param cy center y pixel coordinate
 * @param radius square half-size in pixels
 * @return red-dominant pixel count
 */
static uint32_t _app_red_neighborhood_count(
    const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t cx, uint32_t cy,
    uint32_t radius)
{
    ANN(rgba);
    uint32_t count = 0;
    const uint32_t x0 = cx > radius ? cx - radius : 0;
    const uint32_t y0 = cy > radius ? cy - radius : 0;
    const uint32_t x1 = cx + radius < width ? cx + radius : width - 1u;
    const uint32_t y1 = cy + radius < height ? cy + radius : height - 1u;
    for (uint32_t y = y0; y <= y1; y++)
    {
        for (uint32_t x = x0; x <= x1; x++)
        {
            const uint8_t* px = _pixel_at(rgba, width, height, x, y);
            if (px[0] > 100 && px[0] > px[1] + 45 && px[0] > px[2] + 45)
                count++;
        }
    }
    return count;
}



/**
 * Ensure a closed sharp star ring draws pixels at the repeated-endpoint seam.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_path_closed_star_seam_has_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzVisual* visual = dvz_path(scene, 0);
    AT(visual != NULL);
    enum
    {
        STAR_POINT_COUNT = 11,
    };
    const float tau = 6.28318530718f;
    vec3 positions[STAR_POINT_COUNT] = {{0}};
    DvzColor colors[STAR_POINT_COUNT] = {{0}};
    float widths[STAR_POINT_COUNT] = {0};
    for (uint32_t i = 0; i < STAR_POINT_COUNT; i++)
    {
        const uint32_t k = i % 10u;
        const float radius = (k % 2u) == 0u ? 0.56f : 0.17f;
        const float a = -0.25f * tau + tau * (float)k / 10.0f;
        positions[i][0] = radius * cosf(a);
        positions[i][1] = radius * sinf(a);
        positions[i][2] = 0.0f;
        colors[i] = (DvzColor){255, 0, 0, 255};
        widths[i] = 30.0f;
    }
    uint32_t subpath = STAR_POINT_COUNT;
    AT(dvz_visual_set_data(visual, "position", positions, STAR_POINT_COUNT) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, STAR_POINT_COUNT) == 0);
    AT(dvz_visual_set_data(visual, "stroke_width_px", widths, STAR_POINT_COUNT) == 0);
    AT(dvz_path_set_subpaths(visual, 1, &subpath) == 0);
    AT(dvz_path_set_join(visual, DVZ_PATH_JOIN_ROUND, 4.0f) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_path_closed_star_seam_has_pixels skipped: GPU context creation "
            "failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 128, 128);
    AT(win != NULL);
    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 128);
    AT(height == 128);

    const uint32_t x = width / 2u;
    const uint32_t y_a = (uint32_t)((1.0f - positions[0][1]) * 0.5f * (float)(height - 1u));
    const uint32_t y_b = (uint32_t)((1.0f + positions[0][1]) * 0.5f * (float)(height - 1u));
    const uint32_t seam_count_a = _app_red_neighborhood_count(rgba, width, height, x, y_a, 5);
    const uint32_t seam_count_b = _app_red_neighborhood_count(rgba, width, height, x, y_b, 5);
    AT(seam_count_a > 0 || seam_count_b > 0);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure pixel visuals render nonblank square marks through the offscreen app path.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_app_offscreen_pixel_square_has_nonblank_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* visual = dvz_pixel(scene, 0);
    AT(visual != NULL);

    float position[3] = {0.0f, 0.0f, 0.0f};
    DvzColor color = {255, 0, 255, 255};
    float size = 18.0f;
    AT(dvz_visual_set_data(visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(visual, "color", &color, 1) == 0);
    AT(dvz_visual_set_data(visual, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_pixel_square_has_nonblank_pixels skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    uint32_t magenta_count = 0;
    for (uint32_t i = 0; i < width * height; i++)
    {
        uint8_t* pixel = &rgba[4 * i];
        if (pixel[0] > 200 && pixel[2] > 200)
            magenta_count++;
    }
    AT(magenta_count > 0);

    const uint8_t* corner = _pixel_at(rgba, width, height, 40, 40);
    AT(corner[0] > 200 && corner[2] > 200);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure panel EDL renders an offscreen point scene through the app runtime path.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_points_edl_renders(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);

    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);
    vec3 positions[4] = {
        {-0.25f, -0.15f, -0.20f},
        {+0.20f, -0.05f, +0.15f},
        {-0.05f, +0.20f, +0.35f},
        {+0.18f, +0.18f, -0.35f},
    };
    DvzColor colors[4] = {
        {255, 90, 80, 255},
        {80, 220, 130, 255},
        {80, 140, 255, 255},
        {240, 220, 80, 255},
    };
    float sizes[4] = {28.0f, 30.0f, 26.0f, 24.0f};
    AT(dvz_visual_set_data(visual, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 4) == 0);
    AT(dvz_visual_set_data(visual, "size", sizes, 4) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));
    AT(dvz_panel_set_edl(
           panel, &(DvzEdlDesc){
                      DVZ_STRUCT_INIT_FIELDS(DvzEdlDesc), .radius = 2.0f, .strength = 65.0f,
                      .depth_scale = 1.0f}) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_points_edl_renders skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);
    AT(dvz_panel_set_edl(panel, NULL) == DVZ_OK);
    dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    uint32_t lit_count = 0;
    for (uint32_t i = 0; i < width * height; i++)
    {
        const uint8_t* px = &rgba[4 * i];
        if (px[0] > 40 || px[1] > 40 || px[2] > 40)
            lit_count++;
    }
    AT(lit_count > 0);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure EDL changes captured point pixels while it remains enabled.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_points_edl_changes_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppRgbaCapture disabled = _app_edl_point_capture(suite, false, 0.05f, 0.0f);
    if (disabled.skipped)
    {
        log_warn("test_app_offscreen_points_edl_changes_pixels skipped: GPU context failed");
        tst_skip(suite, disabled.skip_reason);
        return 0;
    }
    AppRgbaCapture enabled = _app_edl_point_capture(suite, true, 0.05f, 90.0f);
    if (enabled.skipped)
    {
        log_warn("test_app_offscreen_points_edl_changes_pixels skipped: GPU context failed");
        dvz_free(disabled.rgba);
        tst_skip(suite, enabled.skip_reason);
        return 0;
    }
    ANN(disabled.rgba);
    ANN(enabled.rgba);
    AT(disabled.width == 64);
    AT(disabled.height == 64);
    AT(enabled.width == disabled.width);
    AT(enabled.height == disabled.height);

    uint32_t changed_count = 0;
    uint32_t darkened_count = 0;
    const uint32_t pixel_count = disabled.width * disabled.height;
    for (uint32_t i = 0; i < pixel_count; i++)
    {
        const uint8_t* a = &disabled.rgba[4 * i];
        const uint8_t* b = &enabled.rgba[4 * i];
        const int lum0 = (int)a[0] + (int)a[1] + (int)a[2];
        const int lum1 = (int)b[0] + (int)b[1] + (int)b[2];
        if (abs(lum0 - lum1) > 8)
            changed_count++;
        if (lum0 > 80 && lum1 + 12 < lum0)
            darkened_count++;
    }
    AT(changed_count > 16);
    AT(darkened_count > 8);
    AT(_app_rgb_sum(enabled.rgba, pixel_count) < _app_rgb_sum(disabled.rgba, pixel_count));

    dvz_free(enabled.rgba);
    dvz_free(disabled.rgba);
    return 0;
}



/**
 * Ensure increasing EDL strength produces a stronger visible response.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_points_edl_strength_changes_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppRgbaCapture weak = _app_edl_point_capture(suite, true, 0.05f, 12.0f);
    if (weak.skipped)
    {
        log_warn(
            "test_app_offscreen_points_edl_strength_changes_pixels skipped: GPU context failed");
        tst_skip(suite, weak.skip_reason);
        return 0;
    }
    AppRgbaCapture strong = _app_edl_point_capture(suite, true, 0.05f, 90.0f);
    if (strong.skipped)
    {
        log_warn(
            "test_app_offscreen_points_edl_strength_changes_pixels skipped: GPU context failed");
        dvz_free(weak.rgba);
        tst_skip(suite, strong.skip_reason);
        return 0;
    }
    ANN(weak.rgba);
    ANN(strong.rgba);
    AT(weak.width == strong.width);
    AT(weak.height == strong.height);

    uint32_t changed_count = 0;
    const uint32_t pixel_count = weak.width * weak.height;
    for (uint32_t i = 0; i < pixel_count; i++)
    {
        const uint8_t* a = &weak.rgba[4 * i];
        const uint8_t* b = &strong.rgba[4 * i];
        const int luminance_a = (int)a[0] + (int)a[1] + (int)a[2];
        const int luminance_b = (int)b[0] + (int)b[1] + (int)b[2];
        if (luminance_a > luminance_b + 12)
            changed_count++;
    }
    AT(changed_count > 8u);
    AT(_app_rgb_sum(strong.rgba, pixel_count) < _app_rgb_sum(weak.rgba, pixel_count));

    dvz_free(strong.rgba);
    dvz_free(weak.rgba);
    return 0;
}



/**
 * Ensure EDL shading is stable when the perspective near clip changes.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_points_edl_projection_stable(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppRgbaCapture near_a = _app_edl_point_capture(suite, true, 0.05f, 90.0f);
    if (near_a.skipped)
    {
        log_warn("test_app_offscreen_points_edl_projection_stable skipped: GPU context failed");
        tst_skip(suite, near_a.skip_reason);
        return 0;
    }
    AppRgbaCapture near_b = _app_edl_point_capture(suite, true, 0.50f, 90.0f);
    if (near_b.skipped)
    {
        log_warn("test_app_offscreen_points_edl_projection_stable skipped: GPU context failed");
        dvz_free(near_a.rgba);
        tst_skip(suite, near_b.skip_reason);
        return 0;
    }
    ANN(near_a.rgba);
    ANN(near_b.rgba);
    AT(near_a.width == near_b.width);
    AT(near_a.height == near_b.height);

    uint64_t total_difference = 0;
    uint32_t changed_count = 0;
    const uint32_t pixel_count = near_a.width * near_a.height;
    for (uint32_t i = 0; i < pixel_count; i++)
    {
        const uint8_t* a = &near_a.rgba[4 * i];
        const uint8_t* b = &near_b.rgba[4 * i];
        uint32_t difference = (uint32_t)abs((int)a[0] - (int)b[0]) +
                              (uint32_t)abs((int)a[1] - (int)b[1]) +
                              (uint32_t)abs((int)a[2] - (int)b[2]);
        total_difference += difference;
        if (difference > 3)
            changed_count++;
    }
    AT(total_difference <= (uint64_t)pixel_count * 3u);
    AT(changed_count <= 8u);

    dvz_free(near_b.rgba);
    dvz_free(near_a.rgba);
    return 0;
}


/**
 * Ensure ordinary AO affects colored ambient lighting without becoming a grayscale overlay.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_mesh_ao_affects_ambient_lighting(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 96, 96, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzLightDesc ambient_desc = dvz_light_desc(DVZ_LIGHT_AMBIENT);
    ambient_desc.color[0] = 1.0f;
    ambient_desc.color[1] = 0.45f;
    ambient_desc.color[2] = 0.18f;
    ambient_desc.intensity = 1.0f;
    DvzLight* ambient = dvz_light(scene, &ambient_desc);
    AT(ambient != NULL);
    DvzLight* ambient_lights[1] = {ambient};
    AT(dvz_panel_set_lights(panel, ambient_lights, 1) == DVZ_OK);

    DvzColor back_color = {188, 196, 205, 255};
    DvzColor front_color = {224, 150, 92, 255};
    AppAoQuad back =
        _app_ao_add_quad(scene, panel, -0.82f, +0.82f, -0.72f, +0.72f, 0.05f, back_color);
    AppAoQuad front =
        _app_ao_add_quad(scene, panel, -0.22f, +0.52f, -0.28f, +0.46f, 0.55f, front_color);
    AT(back.visual != NULL);
    AT(front.visual != NULL);
    AT(_test_set_phong_material(back.visual, 1.0f, 0.0f, 0.0f, 32.0f) == 0);
    AT(_test_set_phong_material(front.visual, 1.0f, 0.0f, 0.0f, 32.0f) == 0);
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[2] = 3.0f;
    AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.03f, 0.035f, 0.045f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_mesh_ao_affects_ambient_lighting skipped: GPU context creation "
            "failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 96, 96);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);
    uint32_t width0 = 0, height0 = 0;
    uint8_t* rgba0 = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width0, &height0, &rgba0) == 0);
    ANN(rgba0);
    AT(width0 == 96);
    AT(height0 == 96);

    DvzAoDesc ao_desc = _app_gtao_desc(false);
    AT(dvz_panel_set_ao(panel, &ao_desc) == DVZ_OK);
    dvz_app_run(app, 1);
    uint32_t width1 = 0, height1 = 0;
    uint8_t* rgba1 = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width1, &height1, &rgba1) == 0);
    ANN(rgba1);
    AT(width1 == width0);
    AT(height1 == height0);

    uint32_t darkened_count = 0;
    uint32_t changed_count = 0;
    uint32_t colored_changed_count = 0;
    const uint32_t pixel_count = width0 * height0;
    for (uint32_t i = 0; i < pixel_count; i++)
    {
        const uint8_t* a = &rgba0[4 * i];
        const uint8_t* b = &rgba1[4 * i];
        int lum0 = (int)a[0] + (int)a[1] + (int)a[2];
        int lum1 = (int)b[0] + (int)b[1] + (int)b[2];
        if (lum0 != lum1)
            changed_count++;
        if (lum0 > 80 && lum1 + 6 < lum0)
            darkened_count++;
        if (lum0 != lum1 && (abs((int)b[0] - (int)b[1]) > 8 || abs((int)b[1] - (int)b[2]) > 8))
            colored_changed_count++;
    }
    AT(changed_count > 0);
    AT(darkened_count > 8);
    AT(colored_changed_count > 8);
    AT(_app_rgb_sum(rgba1, pixel_count) < _app_rgb_sum(rgba0, pixel_count));

    /* AO is a material input: with no ambient term, direct diffuse remains unchanged. */
    AT(dvz_panel_set_ao(panel, NULL) == DVZ_OK);
    AT(_test_set_phong_material(back.visual, 0.0f, 1.0f, 0.0f, 32.0f) == 0);
    AT(_test_set_phong_material(front.visual, 0.0f, 1.0f, 0.0f, 32.0f) == 0);
    AT(_app_ao_render_frames(win, 2));
    uint32_t direct_width = 0, direct_height = 0;
    uint8_t* direct = NULL;
    AT(_app_ao_capture(canvas, &direct_width, &direct_height, &direct));
    AT(direct_width == width0 && direct_height == height0);
    AT(dvz_panel_set_ao(panel, &ao_desc) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t direct_ao_width = 0, direct_ao_height = 0;
    uint8_t* direct_ao = NULL;
    AT(_app_ao_capture(canvas, &direct_ao_width, &direct_ao_height, &direct_ao));
    AT(direct_ao_width == width0 && direct_ao_height == height0);
    AppAoMetrics direct_delta = _app_ao_delta_metrics(direct, direct_ao, pixel_count);
    AT(direct_delta.max_delta <= 1);

    dvz_free(direct_ao);
    dvz_free(direct);
    dvz_free(rgba1);
    dvz_free(rgba0);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure GTAO darkens an analytic-sphere and mesh contact scene.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_sphere_gtao_darkens_contact(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 96, 96, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);

    DvzColor back_color = {184, 192, 202, 255};
    AppAoQuad back =
        _app_ao_add_quad(scene, panel, -0.86f, +0.86f, -0.74f, +0.70f, -0.05f, back_color);
    AT(back.visual != NULL);
    AT(_test_set_phong_material(back.visual, 1.0f, 0.0f, 0.0f, 32.0f) == 0);

    DvzVisual* sphere = dvz_sphere(scene, DVZ_SPHERE_FLAGS_LIGHTING);
    AT(sphere != NULL);
    AT(dvz_sphere_set_mode(sphere, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) == 0);
    vec3 positions[4] = {
        {-0.22f, -0.08f, 0.20f},
        {+0.10f, -0.06f, 0.24f},
        {-0.05f, +0.16f, 0.28f},
        {+0.30f, +0.10f, 0.22f},
    };
    DvzColor colors[4] = {
        {220, 95, 80, 255},
        {80, 190, 125, 255},
        {85, 130, 225, 255},
        {230, 190, 75, 255},
    };
    float radii[4] = {0.28f, 0.27f, 0.25f, 0.23f};
    AT(dvz_visual_set_data(sphere, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(sphere, "color", colors, 4) == 0);
    AT(dvz_visual_set_data(sphere, "radius", radii, 4) == 0);
    AT(_test_set_phong_material(sphere, 1.0f, 0.0f, 0.0f, 32.0f) == 0);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == 0);
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[2] = 3.0f;
    AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.03f, 0.035f, 0.045f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_sphere_gtao_darkens_contact skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 96, 96);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);
    uint32_t width0 = 0, height0 = 0;
    uint8_t* rgba0 = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width0, &height0, &rgba0) == 0);
    ANN(rgba0);
    AT(width0 == 96);
    AT(height0 == 96);

    DvzAoDesc ao_desc = _app_gtao_desc(false);
    AT(dvz_panel_set_ao(panel, &ao_desc) == DVZ_OK);
    dvz_app_run(app, 1);
    uint32_t width1 = 0, height1 = 0;
    uint8_t* rgba1 = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width1, &height1, &rgba1) == 0);
    ANN(rgba1);
    AT(width1 == width0);
    AT(height1 == height0);

    uint32_t darkened_count = 0;
    uint32_t changed_count = 0;
    const uint32_t pixel_count = width0 * height0;
    for (uint32_t i = 0; i < pixel_count; i++)
    {
        const uint8_t* a = &rgba0[4 * i];
        const uint8_t* b = &rgba1[4 * i];
        int lum0 = (int)a[0] + (int)a[1] + (int)a[2];
        int lum1 = (int)b[0] + (int)b[1] + (int)b[2];
        if (lum0 != lum1)
            changed_count++;
        if (lum0 > 80 && lum1 + 6 < lum0)
            darkened_count++;
    }
    AT(changed_count > 0);
    AT(darkened_count > 8);
    AT(_app_rgb_sum(rgba1, pixel_count) < _app_rgb_sum(rgba0, pixel_count));

    dvz_free(rgba1);
    dvz_free(rgba0);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Validate deterministic GTAO across projection scale, projection type, and MSAA.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_gtao_projection_zoom_stability(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 112, 88, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);
    AT(_app_ao_add_test_geometry(scene, panel));
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.015f, 0.02f, 0.03f, 1.0f));
    DvzCameraDesc initial_camera = dvz_camera_desc();
    AT(dvz_panel_set_camera_desc(panel, &initial_camera) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_gtao_projection_zoom_stability skipped: GPU context failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 112, 88);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    uint32_t width = 0, height = 0;
    uint8_t* baseline = NULL;
    AT(_app_ao_capture(canvas, &width, &height, &baseline));
    AT(width == 112 && height == 88);

    DvzAoDesc gtao = _app_gtao_desc(true);
    AT(dvz_panel_set_ao(panel, &gtao) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t ao_width = 0, ao_height = 0;
    uint8_t* ao = NULL;
    AT(_app_ao_capture(canvas, &ao_width, &ao_height, &ao));
    AT(ao_width == width && ao_height == height);

    const uint32_t pixel_count = width * height;
    AppAoMetrics response = _app_ao_metrics(baseline, ao, width, height);
    AT(response.foreground_count > 0);
    AT(response.background_count > 0);
    AT(response.response_count > 0);
    AT(response.dark_background_count == 0);
    AppAoFrameMetrics initial_metrics = _app_ao_frame_metrics(ao, pixel_count);
    AT(initial_metrics.nongray_count == 0);
    AT(_app_ao_background_corners_valid(ao, width, height));
    _app_ao_log_frame_metrics("default", ao, width, height, "perspective", 0.0f, 1);

    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    uint32_t steady_width = 0, steady_height = 0;
    uint8_t* steady = NULL;
    AT(_app_ao_capture(canvas, &steady_width, &steady_height, &steady));
    AT(steady_width == width && steady_height == height);
    AppAoMetrics stationary = _app_ao_delta_metrics(ao, steady, pixel_count);
    AT(stationary.max_delta <= 1);
    AT((uint64_t)stationary.changed_count * 10000u <= pixel_count);

    double minimum_zoom_response = 1.0;
    double maximum_zoom_response = 0.0;
    const float fov_y[] = {0.45f, 0.75f, 1.05f};
    for (uint32_t i = 0; i < sizeof(fov_y) / sizeof(fov_y[0]); i++)
    {
        DvzCameraDesc camera = dvz_camera_desc();
        camera.view.eye[2] = 3.0f;
        camera.projection.fov_y = fov_y[i];
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        AT(dvz_panel_set_ao(panel, NULL) == DVZ_OK);
        AT(_app_ao_render_frames(win, 2));
        uint32_t reference_width = 0, reference_height = 0;
        uint8_t* reference = NULL;
        AT(_app_ao_capture(canvas, &reference_width, &reference_height, &reference));
        AT(reference_width == width && reference_height == height);
        AT(dvz_panel_set_ao(panel, &gtao) == DVZ_OK);
        AT(_app_ao_render_frames(win, 2));
        uint32_t frame_width = 0, frame_height = 0;
        uint8_t* frame = NULL;
        AT(_app_ao_capture(canvas, &frame_width, &frame_height, &frame));
        AT(frame_width == width && frame_height == height);
        AT(_app_rgb_sum(frame, pixel_count) > 0);
        AppAoMetrics zoom_response = _app_ao_metrics(reference, frame, width, height);
        AT(zoom_response.foreground_count > 0);
        AT(zoom_response.response_count > 0);
        AT(zoom_response.dark_background_count == 0);
        double response_fraction =
            (double)zoom_response.response_count / (double)zoom_response.foreground_count;
        if (response_fraction < minimum_zoom_response)
            minimum_zoom_response = response_fraction;
        if (response_fraction > maximum_zoom_response)
            maximum_zoom_response = response_fraction;
        AppAoFrameMetrics frame_metrics = _app_ao_frame_metrics(frame, pixel_count);
        AT(frame_metrics.nongray_count == 0);
        AT(_app_ao_background_corners_valid(frame, width, height));
        _app_ao_log_frame_metrics(
            "zoom", frame, frame_width, frame_height, "perspective", fov_y[i], 1);
        dvz_free(frame);
        dvz_free(reference);
    }
    AT(minimum_zoom_response > 0.001);
    AT(maximum_zoom_response <= minimum_zoom_response * 4.0 + 0.02);

    DvzCameraDesc orthographic = dvz_camera_desc();
    orthographic.view.eye[2] = 3.0f;
    orthographic.projection.type = DVZ_CAMERA_ORTHOGRAPHIC;
    orthographic.projection.ortho_height = 2.4f;
    AT(dvz_panel_set_camera_desc(panel, &orthographic) == DVZ_OK);
    AT(dvz_panel_set_ao(panel, NULL) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t orthographic_reference_width = 0, orthographic_reference_height = 0;
    uint8_t* orthographic_reference = NULL;
    AT(_app_ao_capture(
        canvas, &orthographic_reference_width, &orthographic_reference_height,
        &orthographic_reference));
    AT(orthographic_reference_width == width && orthographic_reference_height == height);
    AT(dvz_panel_set_ao(panel, &gtao) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t orthographic_width = 0, orthographic_height = 0;
    uint8_t* orthographic_rgba = NULL;
    AT(_app_ao_capture(canvas, &orthographic_width, &orthographic_height, &orthographic_rgba));
    AT(orthographic_width == width && orthographic_height == height);
    AT(_app_rgb_sum(orthographic_rgba, pixel_count) > 0);
    AppAoMetrics orthographic_response =
        _app_ao_metrics(orthographic_reference, orthographic_rgba, width, height);
    AT(orthographic_response.foreground_count > 0);
    AT(orthographic_response.response_count > 0);
    AT(orthographic_response.dark_background_count == 0);
    AppAoFrameMetrics orthographic_metrics = _app_ao_frame_metrics(orthographic_rgba, pixel_count);
    AT(orthographic_metrics.nongray_count == 0);
    AT(_app_ao_background_corners_valid(orthographic_rgba, width, height));
    _app_ao_log_frame_metrics(
        "orthographic", orthographic_rgba, orthographic_width, orthographic_height, "orthographic",
        orthographic.projection.ortho_height, 1);
    dvz_free(orthographic_rgba);
    dvz_free(orthographic_reference);

    DvzCameraDesc msaa_camera = dvz_camera_desc();
    msaa_camera.view.eye[2] = 3.0f;
    msaa_camera.projection.fov_y = 0.75f;
    AT(dvz_panel_set_camera_desc(panel, &msaa_camera) == DVZ_OK);
    AT(dvz_panel_set_msaa(panel, NULL) == DVZ_OK);
    AT(dvz_panel_set_ao(panel, NULL) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t msaa1_reference_width = 0, msaa1_reference_height = 0;
    uint8_t* msaa1_reference = NULL;
    AT(_app_ao_capture(canvas, &msaa1_reference_width, &msaa1_reference_height, &msaa1_reference));
    AT(msaa1_reference_width == width && msaa1_reference_height == height);
    AT(dvz_panel_set_ao(panel, &gtao) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t msaa1_width = 0, msaa1_height = 0;
    uint8_t* msaa1 = NULL;
    AT(_app_ao_capture(canvas, &msaa1_width, &msaa1_height, &msaa1));
    AT(msaa1_width == width && msaa1_height == height);
    AT(_app_rgb_sum(msaa1, pixel_count) > 0);
    AppAoFrameMetrics msaa1_metrics = _app_ao_frame_metrics(msaa1, pixel_count);
    AT(msaa1_metrics.nongray_count == 0);
    AT(_app_ao_background_corners_valid(msaa1, width, height));
    AppAoMetrics msaa1_response = _app_ao_metrics(msaa1_reference, msaa1, width, height);
    AT(msaa1_response.response_count > 0);
    AT(msaa1_response.dark_background_count == 0);
    _app_ao_log_frame_metrics(
        "msaa-off", msaa1, msaa1_width, msaa1_height, "perspective", 0.75f, 1);

    DvzMsaaDesc msaa4_desc = dvz_msaa_desc();
    msaa4_desc.sample_count = 4;
    AT(dvz_panel_set_msaa(panel, &msaa4_desc) == DVZ_OK);
    AT(dvz_panel_set_ao(panel, NULL) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t msaa4_reference_width = 0, msaa4_reference_height = 0;
    uint8_t* msaa4_reference = NULL;
    AT(_app_ao_capture(canvas, &msaa4_reference_width, &msaa4_reference_height, &msaa4_reference));
    AT(msaa4_reference_width == width && msaa4_reference_height == height);
    AT(dvz_panel_set_ao(panel, &gtao) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t msaa4_width = 0, msaa4_height = 0;
    uint8_t* msaa4_rgba = NULL;
    AT(_app_ao_capture(canvas, &msaa4_width, &msaa4_height, &msaa4_rgba));
    AT(msaa4_width == width && msaa4_height == height);
    AT(_app_rgb_sum(msaa4_rgba, pixel_count) > 0);
    AppAoFrameMetrics msaa4_metrics = _app_ao_frame_metrics(msaa4_rgba, pixel_count);
    AT(msaa4_metrics.nongray_count == 0);
    AT(_app_ao_background_corners_valid(msaa4_rgba, width, height));
    AppAoMetrics msaa4_response = _app_ao_metrics(msaa4_reference, msaa4_rgba, width, height);
    AT(msaa4_response.response_count > 0);
    AT(msaa4_response.dark_background_count == 0);
    _app_ao_log_frame_metrics(
        "msaa-4x", msaa4_rgba, msaa4_width, msaa4_height, "perspective", 0.75f, 4);
    AppAoMetrics msaa_delta = _app_ao_delta_metrics(msaa1, msaa4_rgba, pixel_count);
    log_info(
        "GTAO pair=msaa-1x-4x max_delta=%u changed=%u pixels=%u", msaa_delta.max_delta,
        msaa_delta.changed_count, pixel_count);
    dvz_free(msaa4_rgba);
    dvz_free(msaa4_reference);
    dvz_free(msaa1);
    dvz_free(msaa1_reference);

    log_info(
        "GTAO projection: fg=%u bg=%u response=%u zoom-response=[%.4f,%.4f] "
        "stationary-max=%u stationary-changed=%u",
        response.foreground_count, response.background_count, response.response_count,
        minimum_zoom_response, maximum_zoom_response, stationary.max_delta,
        stationary.changed_count);
    dvz_free(steady);
    dvz_free(ao);
    dvz_free(baseline);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Validate GTAO panel locality for unequal panel origins and extents.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_gtao_panel_locality(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    AT(figure != NULL);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.08f, 0.15f, 0.35f, 0.70f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.53f, 0.08f, 0.39f, 0.82f});
    AT(left != NULL && right != NULL);
    AT(_app_ao_add_test_geometry(scene, left));
    AT(_app_ao_add_test_geometry(scene, right));
    dvz_panel_set_background_color(left, dvz_color_from_unit(0.015f, 0.02f, 0.03f, 1.0f));
    dvz_panel_set_background_color(right, dvz_color_from_unit(0.015f, 0.02f, 0.03f, 1.0f));
    DvzCameraDesc panel_camera = dvz_camera_desc();
    AT(dvz_panel_set_camera_desc(left, &panel_camera) == DVZ_OK);
    AT(dvz_panel_set_camera_desc(right, &panel_camera) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_gtao_panel_locality skipped: GPU context failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 128, 96);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    uint32_t width = 0, height = 0;
    uint8_t* baseline = NULL;
    AT(_app_ao_capture(canvas, &width, &height, &baseline));
    AT(width == 128 && height == 96);

    DvzAoDesc gtao = _app_gtao_desc(true);
    AT(dvz_panel_set_ao(left, &gtao) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t ao_width = 0, ao_height = 0;
    uint8_t* ao = NULL;
    AT(_app_ao_capture(canvas, &ao_width, &ao_height, &ao));
    AT(ao_width == width && ao_height == height);

    AppAoMetrics response = _app_ao_region_metrics(baseline, ao, width, 11, 15, 43, 66);
    AT(response.foreground_count > 0);
    AT(response.background_count > 0);
    AT(response.response_count > 0);
    AT(response.dark_background_count == 0);

    const uint32_t right_x = 68;
    const uint32_t right_y = 8;
    const uint32_t right_width = 49;
    const uint32_t right_height = 78;
    AppAoMetrics right_delta = _app_ao_region_delta_metrics(
        baseline, ao, width, right_x, right_y, right_width, right_height);
    AT(right_delta.max_delta <= 1);

    const uint32_t left_rect[4] = {8, 12, 49, 72};
    const uint32_t right_rect[4] = {66, 6, 53, 82};
    AppAoMetrics outside_delta =
        _app_ao_outside_delta_metrics(baseline, ao, width, height, left_rect, right_rect);
    AT(outside_delta.max_delta <= 1);

    AT(dvz_panel_set_ao(right, &gtao) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t both_width = 0, both_height = 0;
    uint8_t* both = NULL;
    AT(_app_ao_capture(canvas, &both_width, &both_height, &both));
    AT(both_width == width && both_height == height);
    AppAoMetrics left_delta = _app_ao_region_delta_metrics(ao, both, width, 12, 16, 41, 63);
    AT(left_delta.max_delta <= 1);
    _app_ao_log_frame_metrics("panels-both", both, width, height, "perspective", 0.0f, 1);

    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    uint32_t steady_width = 0, steady_height = 0;
    uint8_t* steady = NULL;
    AT(_app_ao_capture(canvas, &steady_width, &steady_height, &steady));
    AT(steady_width == width && steady_height == height);
    AppAoMetrics stationary = _app_ao_delta_metrics(both, steady, width * height);
    AT(stationary.max_delta <= 1);
    AT((uint64_t)stationary.changed_count * 10000u <= (uint64_t)width * height);

    log_info(
        "GTAO panels response=%u dark-background=%u right-max=%u right-changed=%u left-max=%u "
        "outside-max=%u stationary-max=%u stationary-changed=%u",
        response.response_count, response.dark_background_count, right_delta.max_delta,
        right_delta.changed_count, left_delta.max_delta, outside_delta.max_delta,
        stationary.max_delta, stationary.changed_count);
    dvz_free(steady);
    dvz_free(both);
    dvz_free(ao);
    dvz_free(baseline);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Validate deterministic GTAO after an offscreen resize round trip.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_gtao_resize_stability(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 96, 72, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);
    AT(_app_ao_add_test_geometry(scene, panel));
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.015f, 0.02f, 0.03f, 1.0f));
    DvzCameraDesc resize_camera = dvz_camera_desc();
    AT(dvz_panel_set_camera_desc(panel, &resize_camera) == DVZ_OK);

    DvzAoDesc gtao = _app_gtao_desc(true);
    AT(dvz_panel_set_ao(panel, &gtao) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_gtao_resize_stability skipped: GPU context failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 96, 72);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    AT(_app_ao_render_frames(win, 2));
    uint32_t width = 0, height = 0;
    uint8_t* baseline = NULL;
    AT(_app_ao_capture(canvas, &width, &height, &baseline));
    AT(width == 96 && height == 72);
    AT(_app_rgb_sum(baseline, width * height) > 0);
    AT(_app_ao_background_corners_valid(baseline, width, height));

    _app_ao_log_frame_metrics("resize-start", baseline, width, height, "perspective", 0.0f, 1);

    const uint32_t resize_widths[2] = {128, 80};
    const uint32_t resize_heights[2] = {96, 60};
    for (uint32_t i = 0; i < 2; i++)
    {
        AT(dvz_view_resize(win, resize_widths[i], resize_heights[i]) == DVZ_OK);
        AT(_app_ao_render_frames(win, 2));
        uint32_t resized_width = 0, resized_height = 0;
        uint8_t* resized = NULL;
        AT(_app_ao_capture(canvas, &resized_width, &resized_height, &resized));
        AT(resized_width == resize_widths[i] && resized_height == resize_heights[i]);
        AT(_app_rgb_sum(resized, resized_width * resized_height) > 0);
        AT(_app_ao_background_corners_valid(resized, resized_width, resized_height));
        _app_ao_log_frame_metrics(
            "resize-step", resized, resized_width, resized_height, "perspective", 0.0f, 1);
        dvz_free(resized);
    }

    AT(dvz_view_resize(win, width, height) == DVZ_OK);
    AT(_app_ao_render_frames(win, 2));
    uint32_t roundtrip_width = 0, roundtrip_height = 0;
    uint8_t* roundtrip = NULL;
    AT(_app_ao_capture(canvas, &roundtrip_width, &roundtrip_height, &roundtrip));
    AT(roundtrip_width == width && roundtrip_height == height);
    AT(_app_ao_background_corners_valid(roundtrip, roundtrip_width, roundtrip_height));
    AppAoMetrics roundtrip_delta = _app_ao_delta_metrics(baseline, roundtrip, width * height);
    AT(roundtrip_delta.max_delta <= 1);
    AT((uint64_t)roundtrip_delta.changed_count * 10000u <= (uint64_t)width * height);

    log_info(
        "GTAO resize: roundtrip-max=%u roundtrip-changed=%u", roundtrip_delta.max_delta,
        roundtrip_delta.changed_count);
    dvz_free(roundtrip);
    dvz_free(baseline);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_records_dvzr_frames(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);

    float position[3] = {0.0f, 0.0f, 0.0f};
    DvzColor color = {255, 255, 0, 255};
    float size = 24.0f;
    AT(dvz_visual_set_data(visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(visual, "color", &color, 1) == 0);
    AT(dvz_visual_set_data(visual, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_records_dvzr_frames skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    char path[TST_PATH_MAX] = {0};
    char stream_path[TST_PATH_MAX] = {0};
    int path_rc = tst_tmp_path("dvz_app_offscreen_recording.dvzr", path, sizeof(path));
    AT(path_rc == 0);
    path_rc = dvz_snprintf(stream_path, sizeof(stream_path), "%s/stream.jsonl", path);
    AT(path_rc >= 0 && path_rc < (int)sizeof(stream_path));
    const char* old_record_fps = getenv("DVZ_DRP2_RECORD_FPS");
    bool had_record_fps = old_record_fps != NULL;
    char saved_record_fps[64] = {0};
    if (had_record_fps)
        dvz_strlcpy(saved_record_fps, old_record_fps, sizeof(saved_record_fps));
    AT(tst_setenv("DVZ_DRP2_RECORD_FPS", "0") == 0);
    int record_start = dvz_view_record_start(win, path);
    if (had_record_fps)
        (void)tst_setenv("DVZ_DRP2_RECORD_FPS", saved_record_fps);
    else
        (void)tst_unsetenv("DVZ_DRP2_RECORD_FPS");
    AT(record_start == 0);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_view_record_stop(win) == 0);

    FILE* stream_file = fopen(stream_path, "rb");
    ANN(stream_file);
    bool has_raw_fallback = false;
    char line[4096] = {0};
    while (fgets(line, sizeof(line), stream_file) != NULL)
    {
        if (strstr(line, "\"command_blob\":\"") != NULL)
        {
            has_raw_fallback = true;
            break;
        }
    }
    fclose(stream_file);
    AT(!has_raw_fallback);

    DvzDrp2Recording* recording = dvz_drp2_recording_open(path);
    ANN(recording);
    AT(dvz_drp2_recording_frame_count(recording) == 3);
    const DvzDrp2CommandStream* stream = dvz_drp2_recording_stream(recording);
    ANN(stream);
    AT(dvz_drp2_stream_count(stream) > 0);

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);
    DvzDrp2ValidationResult result = dvz_drp2_recording_execute_all(recording, runtime);
    AT(result.ok);
    dvz_drp2_runtime_destroy(runtime);
    dvz_drp2_recording_close(recording);

    DvzFigure* replay_figure = dvz_figure(scene, 64, 64, 0);
    AT(replay_figure != NULL);
    DvzView* replay = dvz_view_offscreen(app, replay_figure, 64, 64);
    AT(replay != NULL);
    AT(dvz_view_replay_start(replay, path) == 0);
    AT(dvz_view_replay_set_paced(replay, false) == DVZ_OK);
    AT(dvz_view_replay_set_speed(replay, 0.0) == DVZ_ERROR);
    AT(dvz_view_replay_frame_count(replay) == 3);
    AT(dvz_view_render_once(replay) == DVZ_CANVAS_FRAME_READY);

    DvzCanvas* replay_canvas = dvz_view_canvas(replay);
    ANN(replay_canvas);
    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(replay_canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);
    uint32_t yellow_count = 0;
    for (uint32_t i = 0; i < width * height; i++)
    {
        const uint8_t* pixel = &rgba[4 * i];
        if (pixel[0] > 200 && pixel[1] > 200)
            yellow_count++;
    }
    AT(yellow_count > 0);
    dvz_free(rgba);
    AT(dvz_view_replay_stop(replay) == 0);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_image_has_nonblank_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanelDesc desc = {0.0f, 0.0f, 1.0f, 1.0f};
    DvzPanel* panel = dvz_panel(figure, &desc);
    AT(panel != NULL);
    DvzVisual* visual = dvz_image(scene, 0);
    AT(visual != NULL);

    /* Large quad covering most of the panel. TRIANGLE_STRIP order: TL, BL, TR, BR */
    vec3 positions[4] = {
        {-0.9f, -0.9f, 0.0f},
        {-0.9f, 0.9f, 0.0f},
        {0.9f, -0.9f, 0.0f},
        {0.9f, 0.9f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };

    /* Solid red 4x4 texture. */
    uint8_t pixels[4 * 4 * 4];
    for (uint32_t i = 0; i < 4 * 4; i++)
    {
        pixels[i * 4 + 0] = 255;
        pixels[i * 4 + 1] = 0;
        pixels[i * 4 + 2] = 0;
        pixels[i * 4 + 3] = 255;
    }

    AT(dvz_visual_set_data(visual, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(visual, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(visual, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_image_has_nonblank_pixels skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    /* Count pixels that are red-dominant (from the solid red texture). */
    uint32_t red_count = 0;
    for (uint32_t i = 0; i < width * height; i++)
    {
        uint8_t* pixel = &rgba[4 * i];
        if (pixel[0] > 200 && pixel[1] < 50 && pixel[2] < 50)
            red_count++;
    }
    AT(red_count > 0);

    dvz_free(rgba);
    rgba = NULL;

    /* Exceed the portable 4096 fallback with only a small, single-row upload. */
    DvzCapabilitySnapshot caps = {0};
    AT(dvz_view_capabilities(win, &caps));
    if (caps.max_texture_dimension_2d >= 4097)
    {
        enum { TEXTURE_WIDTH = 4097 };
        uint8_t wide_pixels[TEXTURE_WIDTH * 4] = {0};
        for (uint32_t x = 0; x < TEXTURE_WIDTH; x++)
        {
            wide_pixels[4 * x + (x < TEXTURE_WIDTH / 2 ? 0 : 2)] = 255;
            wide_pixels[4 * x + 3] = 255;
        }
        AT(_scene_visual_set_texture_rgba8(
               visual, wide_pixels, TEXTURE_WIDTH, 1, sizeof(wide_pixels)) == DVZ_OK);
        dvz_app_run(app, 1);
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == DVZ_OK);
        const uint8_t* left_px = _pixel_at(rgba, width, height, width / 4, height / 2);
        const uint8_t* right_px = _pixel_at(rgba, width, height, 3 * width / 4, height / 2);
        AT(left_px[0] > 200 && left_px[2] < 50);
        AT(right_px[2] > 200 && right_px[0] < 50);
    }

    if (caps.max_texture_dimension_2d < UINT32_MAX)
    {
        uint32_t invalid_width = caps.max_texture_dimension_2d + 1;
        uint64_t invalid_size = (uint64_t)invalid_width * 4;
        /* Bound this negative fixture even if a future device advertises enormous dimensions. */
        if (invalid_size <= 1024 * 1024)
        {
            uint8_t* invalid_pixels = (uint8_t*)dvz_calloc((size_t)invalid_size, 1);
            AT(invalid_pixels != NULL);
            AT(_scene_visual_set_texture_rgba8(
                   visual, invalid_pixels, invalid_width, 1, invalid_size) == DVZ_OK);
            dvz_free(invalid_pixels);
            AT_EXPECTED_ERROR_STRICT(suite, dvz_view_render_once(win) < 0);
            /* An invalid upload must not poison later valid frames. */
            AT(_scene_visual_set_texture_rgba8(visual, pixels, 4, 4, sizeof(pixels)) == DVZ_OK);
            AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
            dvz_free(rgba);
            rgba = NULL;
            AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == DVZ_OK);
            const uint8_t* recovered_px = _pixel_at(rgba, width, height, width / 2, height / 2);
            AT(recovered_px[0] > 200 && recovered_px[1] < 50 && recovered_px[2] < 50);
        }
    }

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure a scene-generated colorbar renders visible ramp and text pixels offscreen.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_colorbar_has_visible_ramp_and_labels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 256, 192, 0);
    AT(figure != NULL);
    DvzPanel* panel =
        dvz_panel(figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    AT(panel != NULL);

    DvzScale* scale = dvz_scale(
        scene, &(DvzScaleDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CONTINUOUS,
                   .label = "Intensity"});
    AT(scale != NULL);
    dvz_scale_set_domain(scale, 0.0, 1.0);
    DvzColormap* colormap = dvz_colormap(scene, NULL);
    AT(colormap != NULL);
    DvzColormapStop stops[2] = {
        {.position = 0.0, .rgba = {0, 0, 255, 255}},
        {.position = 1.0, .rgba = {255, 0, 0, 255}},
    };
    dvz_colormap_set_stops(colormap, stops, 2);
    dvz_scale_set_colormap(scale, colormap);

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    vec3 positions[4] = {
        {-0.95f, -0.95f, 0.0f},
        {-0.95f, 0.95f, 0.0f},
        {0.95f, -0.95f, 0.0f},
        {0.95f, 0.95f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    int rc = dvz_visual_set_data(image, "position", positions, 4);
    AT(rc == 0);
    rc = dvz_visual_set_data(image, "texcoords", texcoords, 4);
    AT(rc == 0);
    rc = dvz_visual_set_scale(image, "color", scale);
    AT(rc == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_R32_FLOAT,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 8,
                   .height = 8,
                   .depth = 1,
               });
    AT(field != NULL);
    float values[8 * 8] = {0};
    for (uint32_t y = 0; y < 8; y++)
    {
        for (uint32_t x = 0; x < 8; x++)
            values[y * 8 + x] = (float)x / 7.0f;
    }
    bool ok = dvz_sampled_field_set_data(
                  field, &(DvzFieldDataView){
                             DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                             .data = values,
                             .bytes_per_row = 8 * sizeof(float),
                             .rows_per_image = 8,
                         }) == DVZ_OK;
    AT(ok);
    ok = dvz_visual_set_field(image, "field", field) == DVZ_OK;
    AT(ok);
    rc = dvz_panel_add_visual(panel, image, NULL);
    AT(rc == 0);

    DvzColorbar* colorbar = dvz_colorbar(
        panel, scale,
        &(DvzColorbarDesc){
            DVZ_STRUCT_INIT_FIELDS(DvzColorbarDesc),
            .orientation = DVZ_COLORBAR_ORIENTATION_VERTICAL,
            .anchor = DVZ_SCENE_ANCHOR_PANEL_RIGHT,
            .title = "Intensity",
        });
    AT(colorbar != NULL);
    dvz_colorbar_set_format(
        colorbar, &(DvzFormatDesc){DVZ_STRUCT_INIT_FIELDS(DvzFormatDesc), .precision = 1});
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_colorbar_has_visible_ramp_and_labels skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 256, 192);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    AT(canvas != NULL);

    for (uint32_t frame = 0; frame < 3; frame++)
        dvz_app_run(app, 1);

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t* rgba = NULL;
    rc = dvz_canvas_capture_rgba(canvas, &width, &height, &rgba);
    AT(rc == 0);
    AT(rgba != NULL);
    AT(width == 256);
    AT(height == 192);

    uint32_t red_count = 0;
    uint32_t blue_count = 0;
    uint32_t light_count = 0;
    uint32_t dark_count = 0;
    for (uint32_t y = 12; y < height - 12; y++)
    {
        for (uint32_t x = width / 2; x < width - 4; x++)
        {
            const uint8_t* px = _pixel_at(rgba, width, height, x, y);
            if (px[0] > 150 && px[1] < 120 && px[2] < 120)
                red_count++;
            if (px[2] > 150 && px[0] < 120 && px[1] < 120)
                blue_count++;
            if (px[0] > 150 && px[1] > 150 && px[2] > 150)
                light_count++;
            if (px[0] < 30 && px[1] < 30 && px[2] < 30)
                dark_count++;
        }
    }
    AT(red_count > 8);
    AT(blue_count > 8);
    AT(light_count > 8);
    AT(dark_count > 8);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure batched text renders visible pixels through the offscreen app path.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_text_has_nonblank_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel =
        dvz_panel(figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    AT(panel != NULL);

    DvzVisual* text = _scene_text_visual(scene, 0);
    AT(text != NULL);
    const char* strings[1] = {"HI"};
    vec3 positions[1] = {{8.0f, 8.0f, 0.0f}};
    vec2 text_anchors[1] = {{0.0f, 0.0f}};
    float sizes[1] = {16.0f};
    float angles[1] = {0.0f};
    DvzColor colors[1] = {{0, 255, 0, 255}};
    DvzVisualDataUpdate updates[5] = {
        {.attr_name = "position", .data = positions, .item_count = 1},
        {.attr_name = "anchor", .data = text_anchors, .item_count = 1},
        {.attr_name = "size", .data = sizes, .item_count = 1},
        {.attr_name = "color", .data = colors, .item_count = 1},
        {.attr_name = "angle", .data = angles, .item_count = 1},
    };
    AT(dvz_visual_set_strings(text, "text", strings, 1) == 0);
    AT(dvz_visual_set_data_many(text, updates, 5) == 0);
    AT(dvz_panel_add_visual(
           panel, text,
           &(DvzVisualAttachDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = 1,
               .controller_mode = DVZ_CONTROLLER_FIXED,
               .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL}) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_text_has_nonblank_pixels skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    uint32_t green_count = 0;
    for (uint32_t i = 0; i < width * height; i++)
    {
        const uint8_t* pixel = &rgba[4 * i];
        if (pixel[1] > 120 && pixel[0] < 80 && pixel[2] < 80)
            green_count++;
    }
    AT(green_count > 0);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}

/**
 * Ensure SDF-backed text renders visible pixels through the offscreen app path.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_sdf_text_has_nonblank_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 256, 72, 0);
    AT(figure != NULL);
    DvzPanel* panel =
        dvz_panel(figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    AT(panel != NULL);

    DvzVisual* text = _scene_text_visual(scene, 0);
    AT(text != NULL);
    AT(_scene_text_visual_set_renderer(text, DVZ_TEXT_RENDERER_MSDF_ATLAS) == 0);
    const char* strings[1] = {"UTF-8 fallback: A?B cafe? -> ?"};
    vec3 positions[1] = {{6.0f, 12.0f, 0.0f}};
    vec2 text_anchors[1] = {{0.0f, 0.0f}};
    float sizes[1] = {24.0f};
    float angles[1] = {0.0f};
    DvzColor colors[1] = {{0, 255, 0, 255}};
    DvzVisualDataUpdate updates[5] = {
        {.attr_name = "position", .data = positions, .item_count = 1},
        {.attr_name = "anchor", .data = text_anchors, .item_count = 1},
        {.attr_name = "size", .data = sizes, .item_count = 1},
        {.attr_name = "color", .data = colors, .item_count = 1},
        {.attr_name = "angle", .data = angles, .item_count = 1},
    };
    AT(dvz_visual_set_strings(text, "text", strings, 1) == 0);
    AT(dvz_visual_set_data_many(text, updates, 5) == 0);
    AT(dvz_panel_add_visual(
           panel, text,
           &(DvzVisualAttachDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = 1,
               .controller_mode = DVZ_CONTROLLER_FIXED,
               .coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL}) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_sdf_text_has_nonblank_pixels skipped: GPU context creation "
                 "failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 256, 72);
    AT(win != NULL);

    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 256);
    AT(height == 72);

    uint32_t green_count = 0;
    uint32_t green_in_bounds = 0;
    uint32_t isolated_green = 0;
    uint32_t sparse_green = 0;
    uint32_t bounds[4] = {0};
    bool has_bounds = _visual_family_state(text)->text.glyph_visual != NULL &&
                      _app_glyph_pixel_bounds(
                          _visual_family_state(text)->text.glyph_visual, width, height, bounds);
    AT(has_bounds);
    for (uint32_t i = 0; i < width * height; i++)
    {
        const uint8_t* pixel = &rgba[4 * i];
        if (_app_text_green_pixel(pixel))
            green_count++;
    }
    AT(green_count > 0);
    if (has_bounds)
    {
        for (uint32_t y = bounds[1]; y < bounds[3]; y++)
        {
            for (uint32_t x = bounds[0]; x < bounds[2]; x++)
            {
                const uint8_t* pixel = _pixel_at(rgba, width, height, x, y);
                if (!_app_text_green_pixel(pixel))
                    continue;
                green_in_bounds++;
                if (x == bounds[0] || y == bounds[1] || x + 1u >= bounds[2] || y + 1u >= bounds[3])
                    continue;
                bool connected = false;
                uint32_t neighbor_count = 0;
                for (int32_t dy = -1; dy <= 1; dy++)
                {
                    for (int32_t dx = -1; dx <= 1; dx++)
                    {
                        if (dx == 0 && dy == 0)
                            continue;
                        const uint8_t* neighbor = _pixel_at(
                            rgba, width, height, (uint32_t)((int32_t)x + dx),
                            (uint32_t)((int32_t)y + dy));
                        if (_app_text_green_pixel(neighbor))
                        {
                            connected = true;
                            neighbor_count++;
                        }
                    }
                }
                if (!connected)
                    isolated_green++;
                if (neighbor_count <= 2u)
                    sparse_green++;
            }
        }
        uint32_t bounds_pixels = (bounds[2] - bounds[0]) * (bounds[3] - bounds[1]);
        AT(bounds_pixels > 0);
        AT(green_in_bounds * 10u < bounds_pixels * 7u);
        AT(green_in_bounds > 32u);
        AT(isolated_green * 10u < green_in_bounds);
        AT(sparse_green * 15u < green_in_bounds);
    }

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure CPU-rasterized text blocks render through the image visual offscreen path.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_text_block_raster_has_nonblank_pixels(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    AT(figure != NULL);
    DvzPanel* panel =
        dvz_panel(figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    AT(panel != NULL);

    DvzTextBlock block = {0};
    _scene_text_block_init(&block, "Rich <b>block</b> <i>card</i>");
    AT(_scene_text_block_parse(&block) == 0);
    AT(_scene_text_block_measure(
           &block, &(DvzTextBlockLayout){
                       .scene = scene,
                       .max_width_px = 96.0f,
                       .font_size_px = 12.0f,
                       .line_height_px = 15.0f,
                       .padding_px = {3.0f, 3.0f},
                   }) == 0);
    AT(_scene_text_block_rasterize(
           &block, &(DvzTextBlockRasterDesc){
                       .scene = scene,
                       .text_color = {0, 255, 0, 255},
                       .background_color = {0, 0, 0, 0},
                   }) == 0);
    AT(_scene_text_block_realize_image(
           &block, panel,
           &(DvzTextBlockImageDesc){
               .position_px = {12.0f, 12.0f, 0.0f},
               .extent_px = {(float)block.raster_width, (float)block.raster_height},
               .anchor = {-1.0f, -1.0f},
               .pixel_space = true,
               .z_layer = 1,
               .controller_mode = DVZ_CONTROLLER_FIXED,
           }) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_text_block_raster_has_nonblank_pixels skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        _scene_text_block_destroy(&block);
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 128, 96);
    AT(win != NULL);

    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 128);
    AT(height == 96);

    uint32_t green_count = 0;
    for (uint32_t i = 0; i < width * height; i++)
    {
        const uint8_t* pixel = &rgba[4 * i];
        if (_app_text_green_pixel(pixel))
            green_count++;
    }
    AT(green_count > 0);

    dvz_free(rgba);
    _scene_text_block_destroy(&block);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure public rich overlay cards render their background and image-backed text.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_overlay_rich_card_has_visible_pixels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 256, 160, 0);
    AT(figure != NULL);
    DvzPanel* panel =
        dvz_panel(figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzOverlay* overlay = dvz_overlay(panel, 0);
    AT(overlay != NULL);
    DvzOverlayCardStyle style = dvz_overlay_card_style();
    style.background_color = dvz_color_rgba(180, 20, 20, 255);
    style.padding_px[0] = 10.0f;
    style.padding_px[1] = 8.0f;
    style.min_width_px = 120.0f;
    DvzOverlayCard* card = dvz_overlay_card(
        overlay, &(DvzOverlayCardDesc){
                     DVZ_STRUCT_INIT_FIELDS(DvzOverlayCardDesc),
                     .text = "fallback",
                     .placement = DVZ_OVERLAY_CARD_PLACEMENT_BOTTOM_RIGHT,
                     .offset_px = {12.0f, 10.0f},
                 });
    AT(card != NULL);
    AT(dvz_overlay_card_set_style(card, &style) == 0);
    AT(dvz_overlay_card_set_rich_text(
           card, &(DvzOverlayRichTextDesc){
                     DVZ_STRUCT_INIT_FIELDS(DvzOverlayRichTextDesc),
                     .source = "<b>Rich card</b> visible",
                     .max_width_px = 112.0f,
                     .char_width_px = 7.0f,
                     .line_height_px = 14.0f,
                     .scale = 2.0f,
                     .text_color = {0, 255, 0, 255},
                     .background_color = {0, 0, 0, 0},
                 }) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_overlay_rich_card_has_visible_pixels skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 256, 160);
    AT(win != NULL);

    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 256);
    AT(height == 160);

    uint32_t red_count = 0;
    uint32_t green_count = 0;
    for (uint32_t y = height / 2u; y < height; y++)
    {
        for (uint32_t x = width / 2u; x < width; x++)
        {
            const uint8_t* pixel = _pixel_at(rgba, width, height, x, y);
            if (pixel[0] > 120 && pixel[1] < 80 && pixel[2] < 80)
                red_count++;
            if (_app_text_green_pixel(pixel))
                green_count++;
        }
    }
    AT(red_count > 100u);
    AT(green_count > 8u);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_image_field_partial_update_changes_region(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzScale* scale = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CONTINUOUS});
    ANN(scale);
    dvz_scale_set_domain(scale, 0.0, 1.0);
    DvzColormap* colormap = dvz_colormap(scene, NULL);
    ANN(colormap);
    DvzColormapStop stops[2] = {
        {.position = 0.0, .rgba = {0, 0, 255, 255}},
        {.position = 1.0, .rgba = {255, 0, 0, 255}},
    };
    dvz_colormap_set_stops(colormap, stops, 2);
    dvz_scale_set_colormap(scale, colormap);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    vec3 positions[4] = {
        {-0.95f, -0.95f, 0.0f},
        {-0.95f, 0.95f, 0.0f},
        {0.95f, -0.95f, 0.0f},
        {0.95f, 0.95f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    AT(dvz_visual_set_data(image, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(dvz_visual_set_scale(image, "color", scale) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_R32_FLOAT,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 4,
                   .height = 4,
                   .depth = 1,
               });
    ANN(field);
    float values[16] = {0};
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                      .data = values,
                      .bytes_per_row = 4 * sizeof(float),
                      .rows_per_image = 4,
                  }) == DVZ_OK);
    AT(dvz_visual_set_field(image, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_image_field_partial_update_changes_region skipped: GPU context "
            "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width0 = 0, height0 = 0;
    uint8_t* rgba0 = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width0, &height0, &rgba0) == 0);
    ANN(rgba0);
    AT(width0 == 64);
    AT(height0 == 64);

    float patch[8];
    for (uint32_t i = 0; i < 8; i++)
        patch[i] = 1.0f;
    AT(dvz_sampled_field_update_region(
           field, (DvzFieldRegion){.x = 2, .y = 0, .z = 0, .width = 2, .height = 4, .depth = 1},
           &(DvzFieldDataView){
               DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
               .data = patch,
               .bytes_per_row = 2 * sizeof(float),
               .rows_per_image = 4,
           }) == DVZ_OK);

    dvz_app_run(app, 1);

    uint32_t width1 = 0, height1 = 0;
    uint8_t* rgba1 = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width1, &height1, &rgba1) == 0);
    ANN(rgba1);
    AT(width1 == 64);
    AT(height1 == 64);

    const uint8_t* left0 = _pixel_at(rgba0, width0, height0, 16, 32);
    const uint8_t* right0 = _pixel_at(rgba0, width0, height0, 48, 32);
    const uint8_t* left1 = _pixel_at(rgba1, width1, height1, 16, 32);
    const uint8_t* right1 = _pixel_at(rgba1, width1, height1, 48, 32);

    AT(left0[2] > 180);
    AT(right0[2] > 180);
    AT((int)left1[0] - (int)left0[0] < 40);
    AT(abs((int)left1[2] - (int)left0[2]) < 40);
    AT(right1[0] > 180);
    AT(right1[2] < 80);

    dvz_free(rgba1);
    dvz_free(rgba0);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure WBOIT transparent layers are stable when visual order changes.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_wboit_mesh_order_independent_layers(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppWboitCapture forward = _app_wboit_capture(
        suite, false, (DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f}, 32, 32);
    if (forward.skipped)
    {
        log_warn(
            "test_app_offscreen_wboit_mesh_order_independent_layers skipped: GPU context failed");
        tst_skip(suite, forward.skip_reason);
        return 0;
    }
    AppWboitCapture reverse = _app_wboit_capture(
        suite, true, (DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f}, 32, 32);
    if (reverse.skipped)
    {
        log_warn(
            "test_app_offscreen_wboit_mesh_order_independent_layers skipped: GPU context failed");
        tst_skip(suite, reverse.skip_reason);
        return 0;
    }

    uint32_t diff = 0;
    for (uint32_t i = 0; i < 3; i++)
        diff += forward.rgb[i] > reverse.rgb[i] ? forward.rgb[i] - reverse.rgb[i]
                                                : reverse.rgb[i] - forward.rgb[i];
    AT(diff <= 6);
    AT(forward.rgb[0] > 20 || forward.rgb[2] > 20);
    AT(reverse.rgb[0] > 20 || reverse.rgb[2] > 20);
    return 0;
}


/**
 * Ensure WBOIT resolves a panel-local target at a nonzero framebuffer origin.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_wboit_nonzero_panel_origin(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppWboitCapture capture = _app_wboit_capture(
        suite, false, (DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f}, 48, 32);
    if (capture.skipped)
    {
        log_warn("test_app_offscreen_wboit_nonzero_panel_origin skipped: GPU context failed");
        tst_skip(suite, capture.skip_reason);
        return 0;
    }

    AT(capture.rgb[0] > 20 || capture.rgb[2] > 20);
    return 0;
}


/**
 * Ensure opaque sphere coverage is independent of authored color alpha.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_opaque_sphere_alpha_preserves_coverage(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 96, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    dvz_panel_set_background_color(panel, dvz_color_rgb(0, 0, 0));

    DvzVisual* spheres = dvz_sphere(scene, 0);
    ANN(spheres);
    AT(dvz_sphere_set_mode(spheres, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) == DVZ_OK);
    vec3 positions[2] = {{-0.45f, 0.0f, 0.0f}, {+0.45f, 0.0f, 0.0f}};
    float radii[2] = {0.30f, 0.30f};
    DvzColor colors[2] = {{80, 210, 180, 160}, {80, 210, 180, 255}};
    DvzVisualDataUpdate updates[] = {
        {.attr_name = "position", .data = positions, .item_count = 2},
        {.attr_name = "radius", .data = radii, .item_count = 2},
        {.attr_name = "color", .data = colors, .item_count = 2},
    };
    AT(dvz_visual_set_data_many(spheres, updates, 3) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, spheres, NULL) == DVZ_OK);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_opaque_sphere_alpha_preserves_coverage skipped: GPU context "
            "failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 96, 64);
    ANN(view);
    DvzCanvas* canvas = dvz_view_canvas(view);
    ANN(canvas);
    dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == DVZ_OK);
    ANN(rgba);
    AT(width == 96 && height == 64);

    uint32_t left_count = 0;
    uint32_t right_count = 0;
    for (uint32_t y = 16; y < 48; y++)
    {
        for (uint32_t x = 8; x < 40; x++)
        {
            const uint8_t* left = _pixel_at(rgba, width, height, x, y);
            const uint8_t* right = _pixel_at(rgba, width, height, x + 48, y);
            if ((uint32_t)left[0] + left[1] + left[2] > 24)
                left_count++;
            if ((uint32_t)right[0] + right[1] + right[2] > 24)
                right_count++;
        }
    }
    AT(left_count > 100);
    AT(right_count > 100);
    AT(abs((int)left_count - (int)right_count) <= 12);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure source-over transparency blends with background but respects opaque depth.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_source_over_mesh_depth_and_blend(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor background = {20, 30, 180, 255};
    DvzColor transparent = {240, 20, 20, 128};
    DvzColor occluder = {20, 220, 40, 255};
    DvzVisual* background_visual = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.8f, background, DVZ_ALPHA_OPAQUE, true);
    DvzVisual* transparent_visual = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.4f, transparent, DVZ_ALPHA_BLENDED, true);
    DvzVisual* occluder_visual = _app_primitive_add_quad(
        scene, panel, 0.15f, 0.75f, -0.45f, 0.45f, 0.1f, occluder, DVZ_ALPHA_OPAQUE, true);
    ANN(background_visual);
    ANN(transparent_visual);
    ANN(occluder_visual);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_source_over_mesh_depth_and_blend skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    for (uint32_t frame = 0; frame < 3; frame++)
        dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint8_t* blended = _pixel_at(rgba, width, height, width / 4, height / 2);
    const uint8_t* occluded = _pixel_at(rgba, width, height, (5 * width) / 8, height / 2);
    AT(blended[0] > background.r + 60);
    AT(blended[2] > 70);
    AT(blended[1] < 80);
    AT(occluded[1] > 160);
    AT(occluded[1] > occluded[0] + 80);
    AT(occluded[1] > occluded[2] + 80);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure additive RGB accumulation is brighter than source-over for equal transparent layers.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_additive_mesh_blend(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));

    const DvzColor red = {255, 0, 0, 64};
    for (uint32_t i = 0; i < 4; i++)
    {
        DvzVisual* source_over = _app_primitive_add_quad(
            scene, panel, -0.9f, -0.1f, -0.8f, 0.8f, 0.4f, red, DVZ_ALPHA_BLENDED, true);
        DvzVisual* additive = _app_primitive_add_quad(
            scene, panel, +0.1f, +0.9f, -0.8f, 0.8f, 0.4f, red, DVZ_ALPHA_BLENDED, true);
        ANN(source_over);
        ANN(additive);
        AT(dvz_visual_set_blend_mode(additive, DVZ_BLEND_ADDITIVE) == DVZ_OK);
    }

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_additive_mesh_blend skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    for (uint32_t frame = 0; frame < 3; frame++)
        dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == DVZ_OK);
    ANN(rgba);
    const uint8_t* source_over = _pixel_at(rgba, width, height, width / 4, height / 2);
    const uint8_t* additive = _pixel_at(rgba, width, height, 3 * width / 4, height / 2);
    AT(source_over[0] > 160);
    AT(additive[0] > source_over[0] + 20);
    AT(additive[0] > 240);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure depth peeling renders two transparent layers and preserves opaque occlusion.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_depth_peel_mesh_two_layers(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor background = {12, 12, 16, 255};
    DvzColor red = {255, 20, 20, 160};
    DvzColor blue = {20, 20, 255, 160};
    DvzColor occluder = {20, 220, 40, 255};
    DvzVisual* background_visual = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.9f, background, DVZ_ALPHA_OPAQUE, true);
    DvzVisual* red_visual = _app_primitive_add_quad(
        scene, panel, -0.95f, -0.10f, -0.95f, 0.95f, 0.5f, red, DVZ_ALPHA_DEPTH_PEEL, true);
    DvzVisual* blue_visual = _app_primitive_add_quad(
        scene, panel, -0.05f, 0.95f, -0.95f, 0.95f, 0.3f, blue, DVZ_ALPHA_DEPTH_PEEL, true);
    DvzVisual* occluder_visual = _app_primitive_add_quad(
        scene, panel, 0.15f, 0.75f, -0.45f, 0.45f, 0.1f, occluder, DVZ_ALPHA_OPAQUE, true);
    ANN(background_visual);
    ANN(red_visual);
    ANN(blue_visual);
    ANN(occluder_visual);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_depth_peel_mesh_two_layers skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    for (uint32_t frame = 0; frame < 3; frame++)
        dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint32_t region_pixels = 8 * 8;
    uint64_t red_region_r = _app_rgb_region_channel_sum(rgba, width, height, 12, 28, 20, 36, 0);
    uint64_t red_region_b = _app_rgb_region_channel_sum(rgba, width, height, 12, 28, 20, 36, 2);
    uint64_t blue_region_r = _app_rgb_region_channel_sum(rgba, width, height, 28, 28, 36, 36, 0);
    uint64_t blue_region_b = _app_rgb_region_channel_sum(rgba, width, height, 28, 28, 36, 36, 2);
    uint64_t occluded_region_r =
        _app_rgb_region_channel_sum(rgba, width, height, 40, 28, 48, 36, 0);
    uint64_t occluded_region_g =
        _app_rgb_region_channel_sum(rgba, width, height, 40, 28, 48, 36, 1);
    uint64_t occluded_region_b =
        _app_rgb_region_channel_sum(rgba, width, height, 40, 28, 48, 36, 2);

    AT(red_region_r > ((uint64_t)background.r + 45) * region_pixels);
    AT(red_region_r > red_region_b + 30 * region_pixels);
    AT(blue_region_b > ((uint64_t)background.b + 45) * region_pixels);
    AT(blue_region_b > blue_region_r + 30 * region_pixels);
    AT(occluded_region_g > 160 * region_pixels);
    AT(occluded_region_g > occluded_region_r + 80 * region_pixels);
    AT(occluded_region_g > occluded_region_b + 80 * region_pixels);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure depth peeling accumulates a third layer between nearest and farthest transparent quads.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_depth_peel_mesh_three_layers(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor background = {0, 0, 0, 255};
    DvzColor red = {255, 0, 0, 128};
    DvzColor green = {0, 255, 0, 128};
    DvzColor blue = {0, 0, 255, 128};
    DvzVisual* background_visual = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.9f, background, DVZ_ALPHA_OPAQUE, true);
    DvzVisual* red_visual = _app_primitive_add_quad(
        scene, panel, -0.75f, 0.75f, -0.75f, 0.75f, 0.2f, red, DVZ_ALPHA_DEPTH_PEEL, true);
    DvzVisual* green_visual = _app_primitive_add_quad(
        scene, panel, -0.75f, 0.75f, -0.75f, 0.75f, 0.45f, green, DVZ_ALPHA_DEPTH_PEEL, true);
    DvzVisual* blue_visual = _app_primitive_add_quad(
        scene, panel, -0.75f, 0.75f, -0.75f, 0.75f, 0.7f, blue, DVZ_ALPHA_DEPTH_PEEL, true);
    ANN(background_visual);
    ANN(red_visual);
    ANN(green_visual);
    ANN(blue_visual);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_depth_peel_mesh_three_layers skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    for (uint32_t frame = 0; frame < 3; frame++)
        dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint32_t region_pixels = 12 * 12;
    uint64_t region_r = _app_rgb_region_channel_sum(rgba, width, height, 26, 26, 38, 38, 0);
    uint64_t region_g = _app_rgb_region_channel_sum(rgba, width, height, 26, 26, 38, 38, 1);
    uint64_t region_b = _app_rgb_region_channel_sum(rgba, width, height, 26, 26, 38, 38, 2);

    AT(region_r > 100 * region_pixels);
    AT(region_g > 45 * region_pixels);
    AT(region_b > 20 * region_pixels);
    AT(region_r > region_g);
    AT(region_g > region_b);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure zero-alpha layers do not exhaust the fixed dual-peeling budget.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_depth_peel_effective_alpha(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    for (uint32_t mode = 0; mode < 4; mode++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));
        DvzCameraDesc camera = dvz_camera_desc();
        camera.view.eye[2] = 3.0f;
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        bool normals = mode != 0;
        vec3 normal_data[6] = {
            {0, 0, 1}, {0, 0, 1}, {0, 0, 1},
            {0, 0, 1}, {0, 0, 1}, {0, 0, 1},
        };
        DvzColor green = {0, 255, 0, 128};
        DvzVisual* visible = NULL;
        if (mode >= 2)
        {
            visible = _app_ao_add_quad(
                scene, panel, -.8f, .8f, -.8f, .8f, .5f, green).visual;
            AT(dvz_visual_set_alpha_mode(visible, DVZ_ALPHA_DEPTH_PEEL) == DVZ_OK);
        }
        else
        {
            visible = _app_primitive_add_quad(
                scene, panel, -.8f, .8f, -.8f, .8f, .5f, green, DVZ_ALPHA_DEPTH_PEEL, true);
        }
        if (normals && mode < 2)
        {
            AT(dvz_visual_set_data(visible, "normal", normal_data, 6) == DVZ_OK);
        }
        ANN(visible);
        DvzVisual* invisible[10] = {0};
        for (uint32_t i = 0; i < 10; i++)
        {
            DvzColor red = {255, 0, 0, mode < 2 ? 0 : 255};
            float z = i < 5 ? .05f + .08f * i : .55f + .08f * (i - 5);
            if (mode >= 2)
            {
                invisible[i] = _app_ao_add_quad(
                    scene, panel, -.8f, .8f, -.8f, .8f, z, red).visual;
                AT(dvz_visual_set_alpha_mode(invisible[i], DVZ_ALPHA_DEPTH_PEEL) == DVZ_OK);
            }
            else
            {
                invisible[i] = _app_primitive_add_quad(
                    scene, panel, -.8f, .8f, -.8f, .8f, z, red, DVZ_ALPHA_DEPTH_PEEL, true);
            }
            ANN(invisible[i]);
            if (normals && mode < 2)
            {
                AT(dvz_visual_set_data(invisible[i], "normal", normal_data, 6) == DVZ_OK);
            }
            if (mode >= 2)
            {
                DvzMaterialDesc material = dvz_material_desc();
                material.alpha_mode = DVZ_ALPHA_DEPTH_PEEL;
                if (mode == 2)
                    material.opacity = 0.0f;
                else
                    material.base_color_factor[3] = 0.0f;
                AT(dvz_visual_set_material(invisible[i], &material) == DVZ_OK);
            }
            dvz_visual_set_visible(invisible[i], false);
        }
        DvzApp* app = _app_test_create(suite, scene);
        if (app == NULL)
        {
            tst_skip(suite, "GPU context failed");
            dvz_scene_destroy(scene);
            return 0;
        }
        DvzView* view = dvz_view_offscreen(app, figure, 64, 64);
        DvzCanvas* canvas = dvz_view_canvas(view);
        AT(_app_ao_render_frames(view, 2));
        uint32_t width = 0, height = 0;
        uint8_t* baseline = NULL;
        AT(_app_ao_capture(canvas, &width, &height, &baseline));
        const uint8_t* center = _pixel_at(baseline, width, height, 32, 32);
        AT(center[1] > 80);
        for (uint32_t i = 0; i < 10; i++)
            dvz_visual_set_visible(invisible[i], true);
        AT(_app_ao_render_frames(view, 2));
        uint8_t* actual = NULL;
        AT(_app_ao_capture(canvas, &width, &height, &actual));
        AppAoMetrics delta = _app_ao_delta_metrics(baseline, actual, width * height);
        log_info("peel effective-alpha mode %u: max delta %u", mode, delta.max_delta);
        AT(delta.max_delta <= 1);
        dvz_free(actual);
        dvz_free(baseline);

        // Visible outer layers keep zero-alpha interior fragments inside the iterative bounds.
        DvzColor faint = {255, 255, 255, 20};
        for (uint32_t i = 0; i < 2; i++)
        {
            DvzVisual* boundary = _app_primitive_add_quad(
                scene, panel, -.8f, .8f, -.8f, .8f, i == 0 ? 0.0f : .99f,
                faint, DVZ_ALPHA_DEPTH_PEEL, true);
            ANN(boundary);
            if (normals)
            {
                AT(dvz_visual_set_data(boundary, "normal", normal_data, 6) == DVZ_OK);
            }
        }
        for (uint32_t i = 0; i < 10; i++)
            dvz_visual_set_visible(invisible[i], false);
        AT(_app_ao_render_frames(view, 2));
        AT(_app_ao_capture(canvas, &width, &height, &baseline));
        for (uint32_t i = 0; i < 10; i++)
            dvz_visual_set_visible(invisible[i], true);
        AT(_app_ao_render_frames(view, 2));
        AT(_app_ao_capture(canvas, &width, &height, &actual));
        delta = _app_ao_delta_metrics(baseline, actual, width * height);
        log_info("peel interior effective-alpha mode %u: max delta %u", mode, delta.max_delta);
        AT(delta.max_delta <= 1);
        dvz_free(actual);
        dvz_free(baseline);
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
    }
    return 0;
}


/**
 * Ensure AO capture excludes vertex, opacity, and base-color effective-zero-alpha surfaces.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_mesh_ao_effective_alpha(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 96, 96, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzColor gray = {190, 190, 190, 255};
    AppAoQuad back = _app_ao_add_quad(scene, panel, -.82f, .82f, -.72f, .72f, .05f, gray);
    AppAoQuad front = _app_ao_add_quad(scene, panel, -.22f, .52f, -.28f, .46f, .55f, gray);
    ANN(back.visual);
    ANN(front.visual);
    AT(_test_set_phong_material(back.visual, 1, 0, 0, 32) == DVZ_OK);
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[2] = 3.0f;
    AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
    DvzAoDesc ao = _app_gtao_desc(false);
    AT(dvz_panel_set_ao(panel, &ao) == DVZ_OK);
    dvz_visual_set_visible(front.visual, false);
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 96, 96);
    DvzCanvas* canvas = dvz_view_canvas(view);
    AT(_app_ao_render_frames(view, 2));
    uint32_t width = 0, height = 0;
    uint8_t* baseline = NULL;
    AT(_app_ao_capture(canvas, &width, &height, &baseline));
    dvz_visual_set_visible(front.visual, true);
    for (uint32_t mode = 0; mode < 4; mode++)
    {
        DvzColor colors[4] = {gray, gray, gray, gray};
        if (mode == 0)
            for (uint32_t i = 0; i < 4; i++)
                colors[i].a = 0;
        AT(dvz_visual_set_data(front.visual, "color", colors, 4) == DVZ_OK);
        DvzMaterialDesc material = dvz_phong_material_desc();
        material.phong.ambient = 1;
        material.phong.diffuse = 0;
        material.phong.specular = 0;
        if (mode == 1)
            material.opacity = 0;
        if (mode == 2)
            material.base_color_factor[3] = 0;
        AT(dvz_visual_set_material(front.visual, &material) == DVZ_OK);
        AT(_app_ao_render_frames(view, 2));
        uint8_t* actual = NULL;
        AT(_app_ao_capture(canvas, &width, &height, &actual));
        AppAoMetrics delta = _app_ao_delta_metrics(baseline, actual, width * height);
        log_info("AO effective-alpha mode %u: max delta %u", mode, delta.max_delta);
        if (mode < 3)
        {
            AT(delta.max_delta <= 1);
        }
        else
        {
            AT(delta.max_delta > 4);
        }
        dvz_free(actual);
    }
    dvz_free(baseline);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure hidden and zero-alpha scene occluders do not attenuate sampled visuals.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_scene_occlusion_hidden_alpha(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppSceneOcclusionCapture hidden =
        _app_source_over_scene_occlusion_capture_center(suite, true, true, 255);
    if (hidden.skipped)
    {
        log_warn("test_app_offscreen_scene_occlusion_hidden_alpha skipped: GPU context failed");
        tst_skip(suite, hidden.skip_reason);
        return 0;
    }
    AppSceneOcclusionCapture zero =
        _app_source_over_scene_occlusion_capture_center(suite, true, false, 0);
    if (zero.skipped)
    {
        log_warn("test_app_offscreen_scene_occlusion_hidden_alpha skipped: GPU context failed");
        tst_skip(suite, zero.skip_reason);
        return 0;
    }
    AppSceneOcclusionCapture positive =
        _app_source_over_scene_occlusion_capture_center(suite, true, false, 64);
    if (positive.skipped)
    {
        log_warn("test_app_offscreen_scene_occlusion_hidden_alpha skipped: GPU context failed");
        tst_skip(suite, positive.skip_reason);
        return 0;
    }

    uint32_t hidden_sum =
        (uint32_t)hidden.rgb[0] + (uint32_t)hidden.rgb[1] + (uint32_t)hidden.rgb[2];
    uint32_t zero_sum = (uint32_t)zero.rgb[0] + (uint32_t)zero.rgb[1] + (uint32_t)zero.rgb[2];
    AT(hidden.rgb[0] > 140);
    AT(zero.rgb[0] > 140);
    AT(hidden_sum > 150);
    AT(zero_sum > 150);
    AT(hidden_sum > zero_sum ? hidden_sum - zero_sum <= 24 : zero_sum - hidden_sum <= 24);
    AT(hidden.rgb[0] > zero.rgb[0] ? hidden.rgb[0] - zero.rgb[0] <= 24
                                   : zero.rgb[0] - hidden.rgb[0] <= 24);
    AT(hidden.rgb[1] > zero.rgb[1] ? hidden.rgb[1] - zero.rgb[1] <= 24
                                   : zero.rgb[1] - hidden.rgb[1] <= 24);
    AT(positive.rgb[1] > zero.rgb[1] + 30);
    AT(positive.rgb[0] + 20 < zero.rgb[0]);
    return 0;
}


/**
 * Ensure source-over scene occlusion respects visible and hidden occluder policy.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_source_over_scene_occlusion_matrix(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppSceneOcclusionCapture disabled =
        _app_source_over_scene_occlusion_capture_center(suite, false, false, 64);
    if (disabled.skipped)
    {
        log_warn(
            "test_app_offscreen_source_over_scene_occlusion_matrix skipped: GPU context failed");
        tst_skip(suite, disabled.skip_reason);
        return 0;
    }
    AppSceneOcclusionCapture hidden =
        _app_source_over_scene_occlusion_capture_center(suite, true, true, 255);
    if (hidden.skipped)
    {
        log_warn(
            "test_app_offscreen_source_over_scene_occlusion_matrix skipped: GPU context failed");
        tst_skip(suite, hidden.skip_reason);
        return 0;
    }
    AppSceneOcclusionCapture enabled =
        _app_source_over_scene_occlusion_capture_center(suite, true, false, 64);
    if (enabled.skipped)
    {
        log_warn(
            "test_app_offscreen_source_over_scene_occlusion_matrix skipped: GPU context failed");
        tst_skip(suite, enabled.skip_reason);
        return 0;
    }

    AT(disabled.rgb[0] > 120);
    AT(hidden.rgb[0] > 140);
    AT(disabled.rgb[1] > 50);
    AT(hidden.rgb[0] > disabled.rgb[0] + 24);
    AT(hidden.rgb[1] + 25 < disabled.rgb[1]);

    uint32_t diff = 0;
    for (uint32_t i = 0; i < 3; i++)
        diff += disabled.rgb[i] > enabled.rgb[i] ? disabled.rgb[i] - enabled.rgb[i]
                                                 : enabled.rgb[i] - disabled.rgb[i];
    bool matches_disabled = diff <= 6;
    bool visibly_occluded = enabled.rgb[1] > 45 && enabled.rgb[0] + 40 < disabled.rgb[0];
    AT(matches_disabled || visibly_occluded);
    return 0;
}


int test_app_offscreen_lit_primitive_depth_orders_overlap(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    AT(_test_set_ambient_intensity(scene, 1.0f) == DVZ_OK);

    DvzVisual* near_visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    DvzVisual* far_visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    ANN(near_visual);
    ANN(far_visual);

    vec3 near_positions[6] = {
        {-0.9f, -0.9f, 0.1f}, {-0.9f, 0.9f, 0.1f}, {0.9f, -0.9f, 0.1f},
        {0.9f, -0.9f, 0.1f},  {-0.9f, 0.9f, 0.1f}, {0.9f, 0.9f, 0.1f},
    };
    vec3 far_positions[6] = {
        {-0.9f, -0.9f, 0.8f}, {-0.9f, 0.9f, 0.8f}, {0.9f, -0.9f, 0.8f},
        {0.9f, -0.9f, 0.8f},  {-0.9f, 0.9f, 0.8f}, {0.9f, 0.9f, 0.8f},
    };
    vec3 normals[6] = {
        {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f},
    };
    DvzColor near_colors[6];
    DvzColor far_colors[6];
    for (uint32_t i = 0; i < 6; i++)
    {
        near_colors[i] = dvz_color_rgba(32, 64, 255, 255);
        far_colors[i] = dvz_color_rgba(255, 32, 32, 255);
    }

    AT(dvz_visual_set_data(near_visual, "position", near_positions, 6) == 0);
    AT(dvz_visual_set_data(near_visual, "color", near_colors, 6) == 0);
    AT(dvz_visual_set_data(near_visual, "normal", normals, 6) == 0);
    AT(dvz_panel_add_visual(panel, near_visual, NULL) == 0);
    AT(_test_set_phong_material(
           near_visual, 1.0f, 0.0f, 0.25f, 32.0f) == 0);

    AT(dvz_visual_set_data(far_visual, "position", far_positions, 6) == 0);
    AT(dvz_visual_set_data(far_visual, "color", far_colors, 6) == 0);
    AT(dvz_visual_set_data(far_visual, "normal", normals, 6) == 0);
    AT(dvz_panel_add_visual(panel, far_visual, NULL) == 0);
    AT(_test_set_phong_material(
           far_visual, 1.0f, 0.0f, 0.25f, 32.0f) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_lit_primitive_depth_orders_overlap skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(center[2] > 180);
    AT(center[2] > center[0] + 40);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure lit primitive depth cueing darkens farther geometry in an offscreen render.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_lit_primitive_depth_cue_darkens_far(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    AT(_test_set_ambient_intensity(scene, 1.0f) == DVZ_OK);
    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    ANN(visual);

    vec3 positions[12] = {
        {-0.9f, -0.8f, 0.0f}, {-0.9f, 0.8f, 0.0f}, {-0.1f, -0.8f, 0.0f}, {-0.1f, -0.8f, 0.0f},
        {-0.9f, 0.8f, 0.0f},  {-0.1f, 0.8f, 0.0f}, {0.1f, -0.8f, 0.8f},  {0.1f, 0.8f, 0.8f},
        {0.9f, -0.8f, 0.8f},  {0.9f, -0.8f, 0.8f}, {0.1f, 0.8f, 0.8f},   {0.9f, 0.8f, 0.8f},
    };
    vec3 normals[12];
    DvzColor colors[12];
    for (uint32_t i = 0; i < 12; i++)
    {
        normals[i][0] = 0.0f;
        normals[i][1] = 0.0f;
        normals[i][2] = 1.0f;
        colors[i] = dvz_color_rgba(255, 48, 48, 255);
    }

    AT(dvz_visual_set_data(visual, "position", positions, 12) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 12) == 0);
    AT(dvz_visual_set_data(visual, "normal", normals, 12) == 0);
    AT(_test_set_phong_material(visual, 1.0f, 0.0f, 0.25f, 32.0f) ==
       0);
    AT(dvz_visual_set_depth_cue(
           visual, &(DvzDepthCueDesc){
                       DVZ_STRUCT_INIT_FIELDS(DvzDepthCueDesc),
                       .mode = DVZ_DEPTH_CUE_DARKEN,
                       .near_depth = 0.50f,
                       .far_depth = 0.95f,
                       .strength = 1.0f,
                       .background_color = {0.0f, 0.0f, 0.0f, 1.0f},
                   }) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_lit_primitive_depth_cue_darkens_far skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint8_t* near_px = _pixel_at(rgba, width, height, width / 4, height / 2);
    const uint8_t* far_px = _pixel_at(rgba, width, height, (3 * width) / 4, height / 2);
    AT(near_px[0] > 180);
    AT(far_px[0] + 80 < near_px[0]);
    AT(far_px[1] + 20 < near_px[1]);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure an indexed mesh contributes visible pixels through the app offscreen path.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */


int test_app_offscreen_mesh_renders_nonblank(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    DvzVisual* visual = dvz_mesh(scene, 0);
    ANN(visual);

    vec3 positions[4] = {
        {-0.8f, -0.8f, 0.0f},
        {-0.8f, 0.8f, 0.0f},
        {0.8f, -0.8f, 0.0f},
        {0.8f, 0.8f, 0.0f},
    };
    DvzColor colors[4] = {
        {255, 64, 64, 255},
        {64, 255, 64, 255},
        {64, 64, 255, 255},
        {255, 224, 64, 255},
    };
    vec3 normals[4] = {
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
    };
    DvzIndex indices[6] = {0, 1, 2, 2, 1, 3};

    DvzSceneBuffer* index_buffer = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX,
                   .stride = sizeof(DvzIndex),
               });
    ANN(index_buffer);
    AT(dvz_scene_buffer_set_data(index_buffer, indices, sizeof(indices)) == DVZ_OK);

    AT(dvz_visual_set_data(visual, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 4) == 0);
    AT(dvz_visual_set_data(visual, "normal", normals, 4) == 0);
    AT(dvz_visual_set_buffer(visual, "index", index_buffer) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);
    AT(_test_set_phong_material(visual, 1.0f, 0.0f, 0.25f, 32.0f) ==
       0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_mesh_renders_nonblank skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(!(center[0] == 13 && center[1] == 13 && center[2] == 20));

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Rotate one cube point into a stable off-axis view for mesh depth tests.
 *
 * @param x the input x coordinate
 * @param y the input y coordinate
 * @param z the input z coordinate
 * @param out the rotated output coordinate
 */


static void _rotated_mesh_rotate_point(float x, float y, float z, float* out)
{
    ANN(out);
    const float ax = -0.65f;
    const float ay = +0.75f;
    const float cx = cosf(ax);
    const float sx = sinf(ax);
    const float cy = cosf(ay);
    const float sy = sinf(ay);

    const float y1 = cx * y - sx * z;
    const float z1 = sx * y + cx * z;
    const float x2 = cy * x + sy * z1;
    const float z2 = -sy * x + cy * z1;

    out[0] = x2;
    out[1] = y1;
    out[2] = z2;
}



/**
 * Build an indexed cube with duplicated vertices and per-face normals.
 *
 * @param positions the output vertex positions
 * @param colors the output vertex colors
 * @param normals the output vertex normals
 * @param indices the output triangle indices
 */


static void _rotated_mesh_build_cube(
    vec3 positions[24], DvzColor colors[24], vec3 normals[24], DvzIndex indices[36])
{
    const float s = 0.58f;
    const vec3 face_positions[6][4] = {
        {{-s, -s, +s}, {+s, -s, +s}, {+s, +s, +s}, {-s, +s, +s}},
        {{+s, -s, -s}, {-s, -s, -s}, {-s, +s, -s}, {+s, +s, -s}},
        {{-s, -s, -s}, {-s, -s, +s}, {-s, +s, +s}, {-s, +s, -s}},
        {{+s, -s, +s}, {+s, -s, -s}, {+s, +s, -s}, {+s, +s, +s}},
        {{-s, +s, +s}, {+s, +s, +s}, {+s, +s, -s}, {-s, +s, -s}},
        {{-s, -s, -s}, {+s, -s, -s}, {+s, -s, +s}, {-s, -s, +s}},
    };
    const vec3 face_normals[6] = {
        {0.0f, 0.0f, +1.0f}, {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f},
        {+1.0f, 0.0f, 0.0f}, {0.0f, +1.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
    };
    const DvzColor face_colors[6] = {
        {239, 83, 80, 255},  {66, 165, 245, 255}, {102, 187, 106, 255},
        {255, 202, 40, 255}, {171, 71, 188, 255}, {255, 112, 67, 255},
    };

    for (uint32_t face = 0; face < 6; face++)
    {
        float rotated_normal[3] = {0};
        _rotated_mesh_rotate_point(
            face_normals[face][0], face_normals[face][1], face_normals[face][2], rotated_normal);

        for (uint32_t corner = 0; corner < 4; corner++)
        {
            const uint32_t vertex = 4 * face + corner;
            _rotated_mesh_rotate_point(
                face_positions[face][corner][0], face_positions[face][corner][1],
                face_positions[face][corner][2], positions[vertex]);
            colors[vertex] = face_colors[face];
            normals[vertex][0] = rotated_normal[0];
            normals[vertex][1] = rotated_normal[1];
            normals[vertex][2] = rotated_normal[2];
        }

        const uint32_t base = 4 * face;
        indices[6 * face + 0] = base + 0;
        indices[6 * face + 1] = base + 1;
        indices[6 * face + 2] = base + 2;
        indices[6 * face + 3] = base + 0;
        indices[6 * face + 4] = base + 2;
        indices[6 * face + 5] = base + 3;
    }
}


/**
 * Build an indexed object-space cube with duplicated vertices and per-face normals.
 *
 * @param positions the output vertex positions
 * @param colors the output vertex colors
 * @param normals the output vertex normals
 * @param indices the output triangle indices
 */


static void _mesh_build_cube_object_space(
    vec3 positions[24], DvzColor colors[24], vec3 normals[24], DvzIndex indices[36])
{
    const float s = 0.58f;
    const vec3 face_positions[6][4] = {
        {{-s, -s, +s}, {+s, -s, +s}, {+s, +s, +s}, {-s, +s, +s}},
        {{+s, -s, -s}, {-s, -s, -s}, {-s, +s, -s}, {+s, +s, -s}},
        {{-s, -s, -s}, {-s, -s, +s}, {-s, +s, +s}, {-s, +s, -s}},
        {{+s, -s, +s}, {+s, -s, -s}, {+s, +s, -s}, {+s, +s, +s}},
        {{-s, +s, +s}, {+s, +s, +s}, {+s, +s, -s}, {-s, +s, -s}},
        {{-s, -s, -s}, {+s, -s, -s}, {+s, -s, +s}, {-s, -s, +s}},
    };
    const vec3 face_normals[6] = {
        {0.0f, 0.0f, +1.0f}, {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f},
        {+1.0f, 0.0f, 0.0f}, {0.0f, +1.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
    };
    const DvzColor face_colors[6] = {
        {239, 83, 80, 255},  {66, 165, 245, 255}, {102, 187, 106, 255},
        {255, 202, 40, 255}, {171, 71, 188, 255}, {255, 112, 67, 255},
    };

    for (uint32_t face = 0; face < 6; face++)
    {
        for (uint32_t corner = 0; corner < 4; corner++)
        {
            const uint32_t vertex = 4 * face + corner;
            positions[vertex][0] = face_positions[face][corner][0];
            positions[vertex][1] = face_positions[face][corner][1];
            positions[vertex][2] = face_positions[face][corner][2];
            colors[vertex] = face_colors[face];
            normals[vertex][0] = face_normals[face][0];
            normals[vertex][1] = face_normals[face][1];
            normals[vertex][2] = face_normals[face][2];
        }

        const uint32_t base = 4 * face;
        indices[6 * face + 0] = base + 0;
        indices[6 * face + 1] = base + 1;
        indices[6 * face + 2] = base + 2;
        indices[6 * face + 3] = base + 0;
        indices[6 * face + 4] = base + 2;
        indices[6 * face + 5] = base + 3;
    }
}



/**
 * Ensure a rotated indexed mesh resolves hidden faces through depth, not draw order.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */


int test_app_offscreen_rotated_mesh_depth_orders_faces(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    DvzVisual* visual = dvz_mesh(scene, 0);
    ANN(visual);

    vec3 positions[24] = {0};
    DvzColor colors[24] = {0};
    vec3 normals[24] = {0};
    DvzIndex indices[36] = {0};
    _rotated_mesh_build_cube(positions, colors, normals, indices);

    DvzSceneBuffer* index_buffer = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX,
                   .stride = sizeof(DvzIndex),
               });
    ANN(index_buffer);
    AT(dvz_scene_buffer_set_data(index_buffer, indices, sizeof(indices)) == DVZ_OK);

    AT(dvz_visual_set_data(visual, "position", positions, 24) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 24) == 0);
    AT(dvz_visual_set_data(visual, "normal", normals, 24) == 0);
    AT(dvz_visual_set_buffer(visual, "index", index_buffer) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);
    AT(_test_set_phong_material(
           visual, 0.25f, 0.85f, 0.25f, 32.0f) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.05f, 0.05f, 0.08f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_rotated_mesh_depth_orders_faces skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 128, 96);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 128);
    AT(height == 96);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(center[0] > center[1] + 8);
    AT(center[0] > center[2] + 24);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure an object-space cube renders through panel camera and arcball transforms.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */


int test_app_offscreen_camera_arcball_mesh_renders_cube(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzCameraDesc camera_desc = dvz_camera_desc();
    camera_desc.view.eye[2] = 3.0f;
    camera_desc.projection.fov_y = GLM_PI_4f;
    AT(dvz_panel_set_camera_desc(panel, &camera_desc) == 0);
    DvzCamera* camera = dvz_panel_camera(panel);
    ANN(camera);
    DvzController* arcball_controller = dvz_arcball(scene, NULL);
    ANN(arcball_controller);
    DvzArcball* arcball = dvz_controller_arcball(arcball_controller);
    ANN(arcball);
    AT(dvz_panel_bind_controller(panel, arcball_controller, DVZ_DIM_MASK_XYZ) == 0);
    dvz_arcball_initial(arcball, (vec3){+0.6f, -1.2f, +3.0f});

    DvzVisual* visual = dvz_mesh(scene, 0);
    ANN(visual);

    vec3 positions[24] = {0};
    DvzColor colors[24] = {0};
    vec3 normals[24] = {0};
    DvzIndex indices[36] = {0};
    _mesh_build_cube_object_space(positions, colors, normals, indices);

    DvzSceneBuffer* index_buffer = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX,
                   .stride = sizeof(DvzIndex),
               });
    ANN(index_buffer);
    AT(dvz_scene_buffer_set_data(index_buffer, indices, sizeof(indices)) == DVZ_OK);

    AT(dvz_visual_set_data(visual, "position", positions, 24) == 0);
    AT(dvz_visual_set_data(visual, "color", colors, 24) == 0);
    AT(dvz_visual_set_data(visual, "normal", normals, 24) == 0);
    AT(dvz_visual_set_buffer(visual, "index", index_buffer) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);
    AT(_test_set_phong_material(
           visual, 0.25f, 0.85f, 0.25f, 32.0f) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.05f, 0.05f, 0.08f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_camera_arcball_mesh_renders_cube skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 128, 96);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 128);
    AT(height == 96);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(!(center[0] == 13 && center[1] == 13 && center[2] == 20));

    const uint8_t* right = _pixel_at(rgba, width, height, (3 * width) / 4, height / 2);
    AT(right[1] > right[0]);
    AT(right[1] > right[2]);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_shared_field_mixed_runtime_updates(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 96, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzScale* scale0 = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CONTINUOUS});
    DvzScale* scale1 = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CONTINUOUS});
    ANN(scale0);
    ANN(scale1);
    dvz_scale_set_domain(scale0, 0.0, 1.0);
    dvz_scale_set_domain(scale1, 0.0, 1.0);

    DvzColormap* colormap0 = dvz_colormap(scene, NULL);
    DvzColormap* colormap1 = dvz_colormap(scene, NULL);
    ANN(colormap0);
    ANN(colormap1);
    DvzColormapStop base_stops[2] = {
        {.position = 0.0, .rgba = {0, 0, 255, 255}},
        {.position = 1.0, .rgba = {255, 0, 0, 255}},
    };
    dvz_colormap_set_stops(colormap0, base_stops, 2);
    dvz_colormap_set_stops(colormap1, base_stops, 2);
    dvz_scale_set_colormap(scale0, colormap0);
    dvz_scale_set_colormap(scale1, colormap1);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_R32_FLOAT,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 4,
                   .height = 4,
                   .depth = 1,
               });
    ANN(field);
    float values[16] = {0};
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                      .data = values,
                      .bytes_per_row = 4 * sizeof(float),
                      .rows_per_image = 4,
                  }) == DVZ_OK);

    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    vec3 left_positions[4] = {
        {-1.0f, -0.95f, 0.0f},
        {-1.0f, 0.95f, 0.0f},
        {0.0f, -0.95f, 0.0f},
        {0.0f, 0.95f, 0.0f},
    };
    vec3 right_positions[4] = {
        {0.0f, -0.95f, 0.0f},
        {0.0f, 0.95f, 0.0f},
        {1.0f, -0.95f, 0.0f},
        {1.0f, 0.95f, 0.0f},
    };

    DvzVisual* image0 = dvz_image(scene, 0);
    DvzVisual* image1 = dvz_image(scene, 0);
    ANN(image0);
    ANN(image1);
    AT(dvz_visual_set_data(image0, "position", left_positions, 4) == 0);
    AT(dvz_visual_set_data(image0, "texcoords", texcoords, 4) == 0);
    AT(dvz_visual_set_scale(image0, "color", scale0) == 0);
    AT(dvz_visual_set_field(image0, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, image0, NULL) == 0);

    AT(dvz_visual_set_data(image1, "position", right_positions, 4) == 0);
    AT(dvz_visual_set_data(image1, "texcoords", texcoords, 4) == 0);
    AT(dvz_visual_set_scale(image1, "color", scale1) == 0);
    AT(dvz_visual_set_field(image1, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, image1, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_shared_field_mixed_runtime_updates skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 96, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    dvz_app_run(app, 1);

    uint32_t width0 = 0, height0 = 0;
    uint8_t* rgba0 = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width0, &height0, &rgba0) == 0);
    ANN(rgba0);

    DvzColormapStop updated_stops[2] = {
        {.position = 0.0, .rgba = {0, 255, 0, 255}},
        {.position = 1.0, .rgba = {255, 255, 0, 255}},
    };
    dvz_colormap_set_stops(colormap0, updated_stops, 2);

    float patch[8];
    for (uint32_t i = 0; i < 8; i++)
        patch[i] = 1.0f;
    AT(dvz_sampled_field_update_region(
           field, (DvzFieldRegion){.x = 2, .y = 0, .z = 0, .width = 2, .height = 4, .depth = 1},
           &(DvzFieldDataView){
               DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
               .data = patch,
               .bytes_per_row = 2 * sizeof(float),
               .rows_per_image = 4,
           }) == DVZ_OK);

    dvz_app_run(app, 1);

    uint32_t width1 = 0, height1 = 0;
    uint8_t* rgba1 = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width1, &height1, &rgba1) == 0);
    ANN(rgba1);

    const uint8_t* left_left0 = _pixel_at(rgba0, width0, height0, 24, 32);
    const uint8_t* left_left1 = _pixel_at(rgba1, width1, height1, 24, 32);
    const uint8_t* right_left0 = _pixel_at(rgba0, width0, height0, 60, 32);
    const uint8_t* right_left1 = _pixel_at(rgba1, width1, height1, 60, 32);
    const uint8_t* right_right1 = _pixel_at(rgba1, width1, height1, 84, 32);

    AT(left_left0[2] > 180);
    AT((int)left_left1[1] > (int)left_left0[1] + 40);
    AT((int)left_left1[2] + 40 < (int)left_left0[2]);

    AT(right_left0[2] > 180);
    AT(abs((int)right_left1[0] - (int)right_left0[0]) < 40);
    AT(abs((int)right_left1[1] - (int)right_left0[1]) < 40);
    AT(abs((int)right_left1[2] - (int)right_left0[2]) < 40);

    AT(right_right1[0] > 180);
    AT(right_right1[2] < 120);

    dvz_free(rgba1);
    dvz_free(rgba0);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_retained_render_second_frame(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanelDesc desc = {0.0f, 0.0f, 1.0f, 1.0f};
    DvzPanel* panel = dvz_panel(figure, &desc);
    AT(panel != NULL);
    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);

    float position[3] = {0.0f, 0.0f, 0.0f};
    DvzColor color = {255, 255, 0, 255};
    float size = 32.0f;
    AT(dvz_visual_set_data(visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(visual, "color", &color, 1) == 0);
    AT(dvz_visual_set_data(visual, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_retained_render_second_frame skipped: GPU context creation "
                 "failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t yellow_counts[2] = {0, 0};
    for (uint32_t frame = 0; frame < 2; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        AT(width == 64);
        AT(height == 64);

        for (uint32_t i = 0; i < width * height; i++)
        {
            uint8_t* pixel = &rgba[4 * i];
            if (pixel[0] > 200 && pixel[1] > 200)
                yellow_counts[frame]++;
        }
        dvz_free(rgba);
    }
    AT(yellow_counts[0] > 0);
    AT(yellow_counts[1] > 0);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_image_retained_render_second_frame(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanelDesc desc = {0.0f, 0.0f, 1.0f, 1.0f};
    DvzPanel* panel = dvz_panel(figure, &desc);
    AT(panel != NULL);
    DvzVisual* visual = dvz_image(scene, 0);
    AT(visual != NULL);

    vec3 positions[4] = {
        {-0.9f, -0.9f, 0.0f},
        {-0.9f, 0.9f, 0.0f},
        {0.9f, -0.9f, 0.0f},
        {0.9f, 0.9f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4];
    for (uint32_t i = 0; i < 4 * 4; i++)
    {
        pixels[i * 4 + 0] = 255;
        pixels[i * 4 + 1] = 0;
        pixels[i * 4 + 2] = 0;
        pixels[i * 4 + 3] = 255;
    }
    AT(dvz_visual_set_data(visual, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(visual, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(visual, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_image_retained_render_second_frame skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    /* Both frames should show red pixels from the retained texture. */
    uint32_t red_counts[2] = {0, 0};
    for (uint32_t frame = 0; frame < 2; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        AT(width == 64);
        AT(height == 64);

        for (uint32_t i = 0; i < width * height; i++)
        {
            uint8_t* pixel = &rgba[4 * i];
            if (pixel[0] > 200 && pixel[1] < 50 && pixel[2] < 50)
                red_counts[frame]++;
        }
        dvz_free(rgba);
    }
    AT(red_counts[0] > 0);
    AT(red_counts[1] > 0);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure a reused offscreen app/runtime survives repeated resizes with mixed retained visuals.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_resize_reuses_runtime_with_mesh_and_image(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 96, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.05f, 0.05f, 0.08f, 1.0f));
    AT(_test_set_ambient_intensity(scene, 1.0f) == DVZ_OK);

    DvzVisual* mesh = dvz_mesh(scene, 0);
    DvzVisual* image = dvz_image(scene, 0);
    AT(mesh != NULL);
    AT(image != NULL);

    vec3 mesh_positions[4] = {
        {-0.9f, -0.8f, 0.0f},
        {-0.9f, 0.8f, 0.0f},
        {-0.1f, -0.8f, 0.0f},
        {-0.1f, 0.8f, 0.0f},
    };
    DvzColor mesh_colors[4] = {
        {64, 255, 64, 255},
        {64, 255, 64, 255},
        {64, 255, 64, 255},
        {64, 255, 64, 255},
    };
    vec3 mesh_normals[4] = {
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
    };
    DvzIndex mesh_indices[6] = {0, 1, 2, 2, 1, 3};

    DvzSceneBuffer* index_buffer = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX,
                   .stride = sizeof(DvzIndex),
               });
    ANN(index_buffer);
    AT(dvz_scene_buffer_set_data(index_buffer, mesh_indices, sizeof(mesh_indices)) == DVZ_OK);

    AT(dvz_visual_set_data(mesh, "position", mesh_positions, 4) == 0);
    AT(dvz_visual_set_data(mesh, "color", mesh_colors, 4) == 0);
    AT(dvz_visual_set_data(mesh, "normal", mesh_normals, 4) == 0);
    AT(dvz_visual_set_buffer(mesh, "index", index_buffer) == DVZ_OK);
    AT(_test_set_phong_material(mesh, 1.0f, 0.0f, 0.25f, 32.0f) ==
       0);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == 0);

    vec3 image_positions[4] = {
        {0.1f, -0.8f, 0.0f},
        {0.1f, 0.8f, 0.0f},
        {0.9f, -0.8f, 0.0f},
        {0.9f, 0.8f, 0.0f},
    };
    vec2 image_texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4] = {0};
    for (uint32_t i = 0; i < 4 * 4; i++)
    {
        pixels[4 * i + 0] = 255;
        pixels[4 * i + 3] = 255;
    }

    AT(dvz_visual_set_data(image, "position", image_positions, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", image_texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_resize_reuses_runtime_with_mesh_and_image skipped: GPU context "
            "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 96, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    DvzTestGpuFixture* fixture =
        (DvzTestGpuFixture*)tst_context_fixture(suite, TST_SCENE_APP_GPU_FIXTURE);
    ANN(fixture);
    ANN(fixture->runtime);

    const uint32_t sizes[][2] = {
        {96, 64}, {128, 72}, {80, 96}, {144, 80}, {96, 64},
    };
    uint32_t semantic_object_count = 0;
    uint32_t vklite_object_count = 0;

    for (uint32_t frame = 0; frame < sizeof(sizes) / sizeof(sizes[0]); frame++)
    {
        uint32_t expected_width = sizes[frame][0];
        uint32_t expected_height = sizes[frame][1];
        AT(dvz_view_resize(win, expected_width, expected_height) == 0);
        AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

        if (frame == 0)
        {
            ANN(fixture->runtime->semantic_state);
            ANN(fixture->runtime->vklite_state);
            semantic_object_count = fixture->runtime->semantic_state->count;
            vklite_object_count = fixture->runtime->vklite_state->count;
            AT(semantic_object_count > 0);
            AT(vklite_object_count > 0);
        }
        else
        {
            AT(fixture->runtime->semantic_state->count == semantic_object_count);
            AT(fixture->runtime->vklite_state->count == vklite_object_count);
        }

        uint32_t width = 0;
        uint32_t height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        AT(width == expected_width);
        AT(height == expected_height);

        const uint8_t* mesh_center = _pixel_at(rgba, width, height, width / 4, height / 2);
        AT(mesh_center[1] > 180);
        AT(mesh_center[0] < 140);
        AT(mesh_center[2] < 140);

        const uint8_t* image_center = _pixel_at(rgba, width, height, (3 * width) / 4, height / 2);
        AT(image_center[0] > 200);
        AT(image_center[1] < 80);
        AT(image_center[2] < 80);

        dvz_free(rgba);
    }

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}

/**
 * Render one controlled Standard-material primitive fixture.
 *
 * @param suite test context used for shared app resources
 * @param material material descriptor
 * @param color per-vertex semantic color
 * @param ambient_intensity scene ambient light intensity
 * @param directional_intensity scene directional light intensity
 * @return captured RGBA buffer, or skipped=true when no app context is available
 */
static AppRgbaCapture _app_standard_material_capture(
    TstContext* suite, const DvzMaterialDesc* material, DvzColor color,
    float ambient_intensity, float directional_intensity)
{
    ANN(suite);
    ANN(material);
    AppRgbaCapture out = {0};

    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return out;
    DvzFigure* figure = dvz_figure(scene, 96, 96, 0);
    if (figure == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    if (panel == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    DvzLight* ambient = dvz_scene_default_ambient(scene);
    DvzLight* directional = dvz_scene_default_directional(scene);
    if (ambient == NULL || directional == NULL ||
        dvz_light_set_intensity(ambient, ambient_intensity) != DVZ_OK ||
        dvz_light_set_intensity(directional, directional_intensity) != DVZ_OK)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[2] = 3.0f;
    if (dvz_panel_set_camera_desc(panel, &camera) != DVZ_OK)
    {
        dvz_scene_destroy(scene);
        return out;
    }

    DvzVisual* visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    if (visual == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    vec3 positions[6] = {
        {-0.8f, -0.8f, 0.0f}, {-0.8f, +0.8f, 0.0f}, {+0.8f, -0.8f, 0.0f},
        {+0.8f, -0.8f, 0.0f}, {-0.8f, +0.8f, 0.0f}, {+0.8f, +0.8f, 0.0f},
    };
    vec3 normals[6] = {
        {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f},
    };
    DvzColor colors[6] = {color, color, color, color, color, color};
    if (dvz_visual_set_data(visual, "position", positions, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "normal", normals, 6) != DVZ_OK ||
        dvz_visual_set_data(visual, "color", colors, 6) != DVZ_OK ||
        dvz_visual_set_material(visual, material) != DVZ_OK ||
        dvz_panel_add_visual(panel, visual, NULL) != DVZ_OK)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        out.skipped = true;
        out.skip_reason = "GPU context creation failed";
        dvz_scene_destroy(scene);
        return out;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 96, 96);
    if (view != NULL)
    {
        DvzCanvas* canvas = dvz_view_canvas(view);
        if (canvas != NULL)
        {
            dvz_app_run(app, 1);
            if (dvz_canvas_capture_rgba(canvas, &out.width, &out.height, &out.rgba) != DVZ_OK)
                out.rgba = NULL;
        }
    }

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return out;
}



/**
 * Ensure Standard roughness changes the off-axis specular response.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_standard_roughness_changes_highlight(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzMaterialDesc sharp_material = dvz_standard_material_desc();
    sharp_material.standard.roughness = 0.05f;
    sharp_material.standard.specular = 0.50f;
    sharp_material.standard.rim_strength = 0.0f;
    DvzMaterialDesc broad_material = sharp_material;
    broad_material.standard.roughness = 0.95f;
    DvzColor black = {0, 0, 0, 255};
    AppRgbaCapture sharp =
        _app_standard_material_capture(suite, &sharp_material, black, 0.0f, 0.5f);
    AppRgbaCapture broad =
        _app_standard_material_capture(suite, &broad_material, black, 0.0f, 0.5f);
    if (sharp.skipped || broad.skipped)
    {
        dvz_free(sharp.rgba);
        dvz_free(broad.rgba);
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    ANN(sharp.rgba);
    ANN(broad.rgba);
    AT(sharp.width == 96 && sharp.height == 96);
    AT(broad.width == sharp.width && broad.height == sharp.height);
    const uint8_t* sharp_center =
        _pixel_at(sharp.rgba, sharp.width, sharp.height, sharp.width / 2, sharp.height / 2);
    const uint8_t* broad_center =
        _pixel_at(broad.rgba, broad.width, broad.height, broad.width / 2, broad.height / 2);
    AT(broad_center[0] > sharp_center[0] + 40);

    dvz_free(broad.rgba);
    dvz_free(sharp.rgba);
    return 0;
}



/**
 * Ensure Standard metallic suppresses the approximation's diffuse response.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_standard_metallic_suppresses_diffuse(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzMaterialDesc dielectric_material = dvz_standard_material_desc();
    dielectric_material.standard.specular = 0.0f;
    dielectric_material.standard.metallic = 0.0f;
    dielectric_material.standard.rim_strength = 0.0f;
    DvzMaterialDesc metallic_material = dielectric_material;
    metallic_material.standard.metallic = 1.0f;
    DvzColor warm = {210, 130, 70, 255};
    AppRgbaCapture dielectric =
        _app_standard_material_capture(suite, &dielectric_material, warm, 0.0f, 0.5f);
    AppRgbaCapture metallic =
        _app_standard_material_capture(suite, &metallic_material, warm, 0.0f, 0.5f);
    if (dielectric.skipped || metallic.skipped)
    {
        dvz_free(dielectric.rgba);
        dvz_free(metallic.rgba);
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    ANN(dielectric.rgba);
    ANN(metallic.rgba);
    AT(dielectric.width == 96 && dielectric.height == 96);
    AT(metallic.width == dielectric.width && metallic.height == dielectric.height);
    const uint8_t* dielectric_center = _pixel_at(
        dielectric.rgba, dielectric.width, dielectric.height, dielectric.width / 2,
        dielectric.height / 2);
    const uint8_t* metallic_center = _pixel_at(
        metallic.rgba, metallic.width, metallic.height, metallic.width / 2,
        metallic.height / 2);
    AT(dielectric_center[0] > metallic_center[0] + 60);

    dvz_free(metallic.rgba);
    dvz_free(dielectric.rgba);
    return 0;
}



/**
 * Ensure Standard emissive remains visible when scene lights are disabled.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_standard_emissive_survives_unlit_scene(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzMaterialDesc dark_material = dvz_standard_material_desc();
    dark_material.standard.specular = 0.0f;
    dark_material.standard.rim_strength = 0.0f;
    DvzMaterialDesc emissive_material = dark_material;
    emissive_material.standard.emissive[0] = 0.80f;
    emissive_material.standard.emissive[1] = 0.10f;
    emissive_material.standard.emissive[2] = 0.05f;
    DvzColor black = {0, 0, 0, 255};
    AppRgbaCapture dark =
        _app_standard_material_capture(suite, &dark_material, black, 0.0f, 0.0f);
    AppRgbaCapture emissive =
        _app_standard_material_capture(suite, &emissive_material, black, 0.0f, 0.0f);
    if (dark.skipped || emissive.skipped)
    {
        dvz_free(dark.rgba);
        dvz_free(emissive.rgba);
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    ANN(dark.rgba);
    ANN(emissive.rgba);
    AT(dark.width == 96 && dark.height == 96);
    AT(emissive.width == dark.width && emissive.height == dark.height);
    const uint8_t* dark_center =
        _pixel_at(dark.rgba, dark.width, dark.height, dark.width / 2, dark.height / 2);
    const uint8_t* emissive_center = _pixel_at(
        emissive.rgba, emissive.width, emissive.height, emissive.width / 2,
        emissive.height / 2);
    AT(dark_center[0] < 4);
    AT(emissive_center[0] > dark_center[0] + 150);
    AT(emissive_center[0] > emissive_center[1] + 100);

    dvz_free(emissive.rgba);
    dvz_free(dark.rgba);
    return 0;
}


typedef struct AppQueryAfterSubmitProbe
{
    DvzVisual* points;
    uint32_t callback_count;
    bool query_ready;
    DvzQueryResult result;
    int mutation_status;
} AppQueryAfterSubmitProbe;


/**
 * Observe this frame's query before mutating geometry for the following frame.
 *
 * @param view view whose frame was submitted
 * @param user_data test-owned observation state
 */
static void _app_query_after_submit_callback(DvzView* view, void* user_data)
{
    (void)view;
    AppQueryAfterSubmitProbe* probe = (AppQueryAfterSubmitProbe*)user_data;
    ANN(probe);
    probe->callback_count++;
    probe->query_ready = dvz_scene_poll_query(probe->points->scene, &probe->result);
    vec3 next_position[1] = {{0.75f, 0.0f, 0.0f}};
    probe->mutation_status = dvz_visual_set_data(probe->points, "position", next_position, 1);
}


/**
 * Retry unsent geometry uploads and query them before a callback changes the following frame.
 *
 * @param suite active test context
 * @param item active test descriptor
 * @return zero on success
 */
int test_app_offscreen_query_observes_submitted_geometry_before_callback(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.width = 1, .height = 1});
    ANN(panel);
    DvzVisual* points = dvz_point(scene, 0);
    ANN(points);
    dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 initial_position[1] = {{-0.75f, 0.0f, 0.0f}};
    DvzColor color[1] = {{255, 255, 255, 255}};
    float size[1] = {16.0f};
    AT(dvz_visual_set_data(points, "position", initial_position, 1) == 0);
    AT(dvz_visual_set_data(points, "color", color, 1) == 0);
    AT(dvz_visual_set_data(points, "size", size, 1) == 0);
    AT(dvz_panel_add_visual(panel, points, NULL) == 0);
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 64, 64);
    ANN(view);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    DvzCanvas* canvas = dvz_view_canvas(view);
    ANN(canvas);
    uint32_t capture_width = 0;
    uint32_t capture_height = 0;
    unsigned char* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &capture_width, &capture_height, &rgba) == DVZ_OK);
    AT(capture_width == 64 && capture_height == 64);
    ANN(rgba);
    const uint32_t center = 4 * (32 * 64 + 32);
    AT(rgba[center] < 100 && rgba[center + 1] < 100 && rgba[center + 2] < 100);
    dvz_free(rgba);
    rgba = NULL;

    vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
    AT(dvz_visual_set_data(points, "position", position, 1) == 0);
    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 101,
                              .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AppQueryAfterSubmitProbe probe = {.points = points, .mutation_status = -1};
    AT(dvz_view_set_frame_callback(view, _app_query_after_submit_callback, &probe) == DVZ_OK);
    const uint64_t submitted_before_failure = canvas->timeline_value;
    dvz_canvas_test_force_offscreen_submit_status(canvas, VK_ERROR_INITIALIZATION_FAILED);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_view_render_once(view) < 0);
    AT(canvas->timeline_value == submitted_before_failure);
    AT(probe.callback_count == 0);
    AT(scene->pending_query_count == 1);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(canvas->timeline_value > submitted_before_failure);
    AT(probe.callback_count == 1);
    AT(probe.query_ready);
    AT(probe.result.request_id == 101);
    AT(probe.result.hit);
    AT(probe.result.resolved_id == 0);
    AT(probe.mutation_status == 0);
    AT(scene->pending_query_count == 0);

    // Query geometry has its own upload path. Check the actual submitted color target too:
    // retained CPU data has already moved right, while this frame must show the retried center.
    AT(dvz_canvas_capture_rgba(canvas, &capture_width, &capture_height, &rgba) == DVZ_OK);
    AT(capture_width == 64 && capture_height == 64);
    ANN(rgba);
    AT(rgba[center] > 200 && rgba[center + 1] > 200 && rgba[center + 2] > 200);
    dvz_free(rgba);
    rgba = NULL;

    AT(dvz_view_set_frame_callback(view, NULL, NULL) == DVZ_OK);
    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 102,
                              .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 102);
    AT(!result.hit);
    AT(!dvz_scene_poll_query(scene, &result));
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure app-owned request execution stays steady across repeated query frames.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_query_request_steady_state(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    AT(panel != NULL);

    DvzVisual* points = dvz_point(scene, 0);
    AT(points != NULL);
    dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 point_pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor point_color[1] = {{255, 255, 0, 255}};
    float point_size[1] = {24.0f};
    AT(dvz_visual_set_data(points, "position", point_pos, 1) == 0);
    AT(dvz_visual_set_data(points, "color", point_color, 1) == 0);
    AT(dvz_visual_set_data(points, "size", point_size, 1) == 0);
    AT(dvz_panel_add_visual(panel, points, NULL) == 0);

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4] = {0};
    for (uint32_t i = 0; i < 16; i++)
    {
        pixels[4 * i + 0] = 255;
        pixels[4 * i + 3] = 255;
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(
           panel, image,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = -1}) ==
       0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_query_request_steady_state skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    for (uint32_t frame = 0; frame < 8; frame++)
    {
        uint64_t first_id = 100 + frame;
        uint64_t second_id = 200 + frame;
        AT(dvz_panel_query_px(
               panel, 32.0, 32.0,
               &(DvzQueryRequest){
                   DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = first_id,
                   .target = DVZ_SCENE_TARGET_ITEM}) == 0);
        AT(dvz_panel_query_px(
               panel, 32.0, 32.0,
               &(DvzQueryRequest){
                   DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = second_id,
                   .target = DVZ_SCENE_TARGET_ITEM}) == 0);
        AT(scene->pending_query_count == 2);

        AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
        AT(scene->pending_query_count == 0);

        DvzQueryResult first = {0};
        DvzQueryResult second = {0};
        AT(dvz_scene_poll_query(scene, &first));
        AT(dvz_scene_poll_query(scene, &second));
        AT(first.hit);
        AT(second.hit);
        AT(first.request_id == first_id || first.request_id == second_id);
        AT(second.request_id == first_id || second.request_id == second_id);
        AT(first.request_id != second.request_id);
        AT(first.resolved_target == DVZ_SCENE_TARGET_ITEM);
        AT(second.resolved_target == DVZ_SCENE_TARGET_ITEM);
        AT(first.resolved_id == 0);
        AT(second.resolved_id == 0);

        AT(!dvz_scene_poll_query(scene, &second));
        AT(scene->query_result_count == 0);
    }

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Exercise the first public C surface expected by a GSP adapter.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_gsp_first_slice_smoke(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    AT(panel != NULL);

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_PIXEL);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4] = {0};
    for (uint32_t i = 0; i < 16; i++)
    {
        pixels[4 * i + 0] = 220;
        pixels[4 * i + 1] = 40;
        pixels[4 * i + 2] = 40;
        pixels[4 * i + 3] = 255;
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(
           panel, image,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = -1}) ==
       0);

    DvzVisual* points = dvz_point(scene, 0);
    AT(points != NULL);
    dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 point_pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor point_color[1] = {{255, 255, 0, 255}};
    float point_diameter[1] = {20.0f};
    AT(dvz_visual_set_data(points, "position", point_pos, 1) == 0);
    AT(dvz_visual_set_data(points, "color", point_color, 1) == 0);
    AT(dvz_visual_set_data(points, "diameter_px", point_diameter, 1) == 0);
    AT(dvz_panel_add_visual(panel, points, NULL) == 0);

    const DvzId scene_id = dvz_scene_id(scene);
    const DvzId figure_id = dvz_figure_id(figure);
    const DvzId panel_id = dvz_panel_id(panel);
    const DvzId image_id = dvz_visual_id(image);
    const DvzId points_id = dvz_visual_id(points);
    AT(scene_id != DVZ_ID_NONE);
    AT(figure_id != DVZ_ID_NONE);
    AT(panel_id != DVZ_ID_NONE);
    AT(image_id != DVZ_ID_NONE);
    AT(points_id != DVZ_ID_NONE);
    AT(image_id != points_id);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_gsp_first_slice_smoke skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    char png_path[TST_PATH_MAX] = {0};
    int path_rc = tst_tmp_path("dvz_gsp_first_slice_smoke.png", png_path, sizeof(png_path));
    AT(path_rc == 0);
    AT(dvz_view_capture_png(win, png_path) == 0);

    DvzQueryRequest point_request = dvz_query_request();
    point_request.request_id = 1001;
    point_request.target = DVZ_SCENE_TARGET_ITEM;
    DvzQueryRequest image_request = dvz_query_request();
    image_request.request_id = 1002;
    image_request.target = DVZ_SCENE_TARGET_PIXEL;
    AT(dvz_panel_query_px(panel, 32.0, 32.0, &point_request) == 0);
    AT(dvz_panel_query_px(panel, 8.0, 8.0, &image_request) == 0);

    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

    DvzQueryResult first = {0};
    DvzQueryResult second = {0};
    AT(dvz_scene_poll_query(scene, &first));
    AT(dvz_scene_poll_query(scene, &second));
    AT(!dvz_scene_poll_query(scene, &second));

    DvzQueryResult* point_result = first.request_id == point_request.request_id ? &first : &second;
    DvzQueryResult* image_result = first.request_id == image_request.request_id ? &first : &second;
    AT(point_result != image_result);

    AT(point_result->hit);
    AT(point_result->scene_id == scene_id);
    AT(point_result->figure_id == figure_id);
    AT(point_result->panel_id == panel_id);
    AT(point_result->visual_id == points_id);
    AT(point_result->visual_family == DVZ_SCENE_VISUAL_FAMILY_POINT);
    AT(point_result->resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(point_result->item_id == 0);

    AT(image_result->hit);
    AT(image_result->scene_id == scene_id);
    AT(image_result->figure_id == figure_id);
    AT(image_result->panel_id == panel_id);
    AT(image_result->visual_id == image_id);
    AT(image_result->visual_family == DVZ_SCENE_VISUAL_FAMILY_IMAGE);
    AT(image_result->resolved_target == DVZ_SCENE_TARGET_PIXEL);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



static uint8_t _test_pixel_luma(const uint8_t* pixel)
{
    ANN(pixel);
    return (uint8_t)(((uint32_t)pixel[0] + (uint32_t)pixel[1] + (uint32_t)pixel[2]) / 3);
}



static bool _test_pixel_red_point(const uint8_t* pixel)
{
    ANN(pixel);
    return pixel[0] > 160 && pixel[0] > pixel[1] + 80 && pixel[0] > pixel[2] + 80;
}



static bool _test_pixel_pale_halo(const uint8_t* pixel)
{
    ANN(pixel);
    return pixel[0] > 120 && pixel[1] > 120 && pixel[2] > 120;
}



/**
 * Render the GSP checker/image + filled point overlay case and assert that nearest sampling and
 * zero-stroke point styling are visible in readback pixels.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_gsp_image_nearest_point_no_stroke_smoke(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    AT(panel != NULL);

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    AT(dvz_image_set_sampling(image, DVZ_IMAGE_SAMPLING_NEAREST) == 0);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    DvzColor pixels[4 * 4] = {0};
    for (uint32_t y = 0; y < 4; y++)
    {
        for (uint32_t x = 0; x < 4; x++)
        {
            const bool central_dark = (x == 1 || x == 2) && (y == 1 || y == 2);
            const bool dark = central_dark || ((x + y) % 2 == 0);
            pixels[y * 4 + x] = dark ? (DvzColor){8, 8, 8, 255} : (DvzColor){245, 245, 245, 255};
        }
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(
           panel, image,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = -1}) ==
       0);

    DvzVisual* point = dvz_point(scene, 0);
    AT(point != NULL);
    vec3 point_pos[1] = {{-0.25f, -0.25f, 0.0f}};
    DvzColor point_color[1] = {{255, 0, 0, 255}};
    float diameter_px[1] = {8.0f};
    DvzPointStyleDesc style = dvz_point_style_desc();
    style.stroke_width_px = 0.0f;
    style.aspect = DVZ_SHAPE_ASPECT_FILLED;
    style.edge_color = (DvzColor){255, 255, 255, 255};
    AT(dvz_point_set_style(point, &style) == 0);
    AT(dvz_visual_set_data(point, "position", point_pos, 1) == 0);
    AT(dvz_visual_set_data(point, "color", point_color, 1) == 0);
    AT(dvz_visual_set_data(point, "diameter_px", diameter_px, 1) == 0);
    AT(dvz_panel_add_visual(panel, point, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_gsp_image_nearest_point_no_stroke_smoke skipped: GPU context "
                 "failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    char png_path[TST_PATH_MAX] = {0};
    int path_rc = tst_tmp_path(
        "dvz_gsp_image_nearest_point_no_stroke_smoke.png", png_path, sizeof(png_path));
    AT(path_rc == 0);
    AT(dvz_view_capture_png(win, png_path) == 0);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == 64);
    AT(height == 64);

    uint32_t checker_dark = 0;
    uint32_t checker_light = 0;
    uint32_t checker_mid = 0;
    const uint32_t cell_centers[4] = {8, 24, 40, 56};
    for (uint32_t y_idx = 0; y_idx < 4; y_idx++)
    {
        for (uint32_t x_idx = 0; x_idx < 4; x_idx++)
        {
            const uint32_t x = cell_centers[x_idx];
            const uint32_t y = cell_centers[y_idx];
            const uint8_t* pixel = &rgba[4 * (y * width + x)];
            if (_test_pixel_red_point(pixel))
                continue;

            const uint8_t luma = _test_pixel_luma(pixel);
            if (luma < 35)
                checker_dark++;
            else if (luma > 210)
                checker_light++;
            else
                checker_mid++;
        }
    }
    AT(checker_dark >= 8);
    AT(checker_light >= 2);
    AT(checker_mid == 0);

    uint32_t red_count = 0;
    uint32_t min_x = width, min_y = height, max_x = 0, max_y = 0;
    for (uint32_t y = 0; y < height; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            const uint8_t* pixel = &rgba[4 * (y * width + x)];
            if (!_test_pixel_red_point(pixel))
                continue;
            red_count++;
            if (x < min_x)
                min_x = x;
            if (y < min_y)
                min_y = y;
            if (x > max_x)
                max_x = x;
            if (y > max_y)
                max_y = y;
        }
    }
    AT(red_count >= 20);
    AT(max_x > min_x);
    AT(max_y > min_y);

    const uint32_t ring_min_x = min_x > 3 ? min_x - 3 : 0;
    const uint32_t ring_min_y = min_y > 3 ? min_y - 3 : 0;
    const uint32_t ring_max_x = max_x + 3 < width ? max_x + 3 : width - 1;
    const uint32_t ring_max_y = max_y + 3 < height ? max_y + 3 : height - 1;
    uint32_t pale_ring = 0;
    for (uint32_t y = ring_min_y; y <= ring_max_y; y++)
    {
        for (uint32_t x = ring_min_x; x <= ring_max_x; x++)
        {
            if (x >= min_x && x <= max_x && y >= min_y && y <= max_y)
                continue;
            const uint8_t* pixel = &rgba[4 * (y * width + x)];
            if (_test_pixel_pale_halo(pixel))
                pale_ring++;
        }
    }
    AT(pale_ring == 0);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/* Agg image_filter_hanning weight (radius 1). */
static double _test_hanning_weight(double x)
{
    return fabs(x) < 1.0 ? 0.5 + 0.5 * cos(M_PI * x) : 0.0;
}



/**
 * Build the normalized per-axis Hanning resampling weights of Agg's affine resampler.
 *
 * Display pixel p samples the texture at (p + 0.5) * scale texels with a kernel radius of
 * max(scale, 1) texels and clamped edges, where scale is texels per display pixel.
 *
 * @param n_src source texel count
 * @param n_dst display pixel count
 * @return n_dst x n_src row-major weights, to be freed by the caller
 */
static double* _test_hanning_axis_weights(uint32_t n_src, uint32_t n_dst)
{
    double* weights = (double*)dvz_calloc((size_t)n_src * n_dst, sizeof(double));
    ANN(weights);
    const double scale = (double)n_src / (double)n_dst;
    const double radius = scale > 1.0 ? scale : 1.0;
    for (uint32_t p = 0; p < n_dst; p++)
    {
        const double center = (p + 0.5) * scale - 0.5;
        const int lo = (int)ceil(center - radius);
        const int hi = (int)floor(center + radius);
        double total = 0.0;
        for (int i = lo; i <= hi; i++)
        {
            const double w = _test_hanning_weight((i - center) / radius);
            const int clamped = i < 0 ? 0 : (i >= (int)n_src ? (int)n_src - 1 : i);
            weights[(size_t)p * n_src + (uint32_t)clamped] += w;
            total += w;
        }
        for (uint32_t i = 0; i < n_src; i++)
            weights[(size_t)p * n_src + i] /= total;
    }
    return weights;
}



/**
 * Fill an opaque RGBA texture for one Hanning comparison case.
 *
 * @param pixels output texels, row 0 at the top of the image
 * @param width texture width
 * @param height texture height
 * @param chirp whether to use a high-frequency radial chirp instead of seeded noise
 */
static void _test_hanning_texture(uint8_t* pixels, uint32_t width, uint32_t height, bool chirp)
{
    ANN(pixels);
    uint32_t state = 0x9E3779B9u;
    for (uint32_t y = 0; y < height; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            uint8_t* px = &pixels[4 * (y * width + x)];
            if (chirp)
            {
                /* Radial chirp with alternating rows on the left third, like Matplotlib's
                 * image_antialiasing example. */
                const double fx = (double)x / width - 0.5, fy = (double)y / height - 0.5;
                const double r = sqrt(fx * fx + fy * fy);
                double a = sin(2.0 * M_PI * (5.0 * r + 50.0 * r * r));
                if (x < width / 3)
                    a = (y % 2 == 0) ? -1.0 : 1.0;
                const uint8_t g = (uint8_t)((a + 1.0) * 0.5 * 255.0);
                px[0] = g;
                px[1] = (uint8_t)(255 - g);
                px[2] = (uint8_t)(255.0 * (double)x / (width - 1));
            }
            else
            {
                for (uint32_t c = 0; c < 3; c++)
                {
                    state ^= state << 13;
                    state ^= state >> 17;
                    state ^= state << 5;
                    px[c] = (uint8_t)(state >> 24);
                }
            }
            px[3] = 255;
        }
    }
}



/**
 * Render one Hanning-sampled image filling a figure and compare it with the CPU Agg model.
 *
 * @param suite the test suite
 * @param tex_w texture width
 * @param tex_h texture height
 * @param fig_w figure width in pixels
 * @param fig_h figure height in pixels
 * @param chirp texture pattern selector
 * @param out_max maximum absolute RGB channel difference
 * @param out_mean mean absolute RGB channel difference
 * @return 0 on success, 1 when the GPU is unavailable
 */
static int _test_hanning_image_case(
    TstContext* suite, uint32_t tex_w, uint32_t tex_h, uint32_t fig_w, uint32_t fig_h, bool chirp,
    int* out_max, double* out_mean)
{
    ANN(suite);
    ANN(out_max);
    ANN(out_mean);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, fig_w, fig_h, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    AT(panel != NULL);

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    AT(dvz_image_set_sampling(image, DVZ_IMAGE_SAMPLING_HANNING) == DVZ_OK);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    /* Texture row 0 at the top of the figure. */
    vec2 texcoords[4] = {
        {0.0f, 1.0f},
        {0.0f, 0.0f},
        {1.0f, 1.0f},
        {1.0f, 0.0f},
    };
    uint8_t* pixels = (uint8_t*)dvz_calloc((size_t)tex_w * tex_h, 4);
    ANN(pixels);
    _test_hanning_texture(pixels, tex_w, tex_h, chirp);
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, pixels, tex_w, tex_h, 4u * tex_w * tex_h) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        dvz_free(pixels);
        dvz_scene_destroy(scene);
        return 1;
    }
    DvzView* win = dvz_view_offscreen(app, figure, fig_w, fig_h);
    AT(win != NULL);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);
    AT(width == fig_w);
    AT(height == fig_h);

    double* wx = _test_hanning_axis_weights(tex_w, fig_w);
    double* wy = _test_hanning_axis_weights(tex_h, fig_h);
    double* rows = (double*)dvz_calloc((size_t)fig_h * tex_w * 3, sizeof(double));
    ANN(rows);
    for (uint32_t y = 0; y < fig_h; y++)
        for (uint32_t j = 0; j < tex_h; j++)
        {
            const double w = wy[(size_t)y * tex_h + j];
            if (w == 0.0)
                continue;
            for (uint32_t i = 0; i < tex_w; i++)
                for (uint32_t c = 0; c < 3; c++)
                    rows[((size_t)y * tex_w + i) * 3 + c] +=
                        w * pixels[4 * ((size_t)j * tex_w + i) + c];
        }
    int max_diff = 0;
    double sum_diff = 0.0;
    for (uint32_t y = 0; y < fig_h; y++)
        for (uint32_t x = 0; x < fig_w; x++)
            for (uint32_t c = 0; c < 3; c++)
            {
                double ref = 0.0;
                for (uint32_t i = 0; i < tex_w; i++)
                    ref += wx[(size_t)x * tex_w + i] * rows[((size_t)y * tex_w + i) * 3 + c];
                const int diff =
                    abs((int)lround(ref) - (int)rgba[4 * ((size_t)y * fig_w + x) + c]);
                max_diff = diff > max_diff ? diff : max_diff;
                sum_diff += diff;
            }
    *out_max = max_diff;
    *out_mean = sum_diff / ((double)fig_w * fig_h * 3);

    dvz_free(rows);
    dvz_free(wx);
    dvz_free(wy);
    dvz_free(rgba);
    dvz_free(pixels);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Render Hanning-sampled images and compare them with Agg's Hanning resampling model.
 *
 * Covers upsampling (2.3 display pixels per texel), downsampling (0.4 pixels per texel on a
 * high-frequency chirp), and a non-square scale (upsampled in x, downsampled in y).
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_image_hanning_matches_agg_model(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const struct
    {
        const char* name;
        uint32_t tex_w, tex_h, fig_w, fig_h;
        bool chirp;
    } cases[] = {
        {"upsample", 40, 30, 92, 69, false},
        {"downsample", 250, 250, 100, 100, true},
        {"non-square", 60, 40, 150, 24, false},
    };
    for (uint32_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++)
    {
        int max_diff = 0;
        double mean_diff = 0.0;
        if (_test_hanning_image_case(
                suite, cases[k].tex_w, cases[k].tex_h, cases[k].fig_w, cases[k].fig_h,
                cases[k].chirp, &max_diff, &mean_diff) != 0)
        {
            log_warn(
                "test_app_offscreen_image_hanning_matches_agg_model skipped: GPU unavailable");
            return 0;
        }
        log_info(
            "Hanning %s (%ux%u -> %ux%u): max diff %d, mean diff %.3f", cases[k].name,
            cases[k].tex_w, cases[k].tex_h, cases[k].fig_w, cases[k].fig_h, max_diff, mean_diff);
        AT(max_diff <= 3);
        AT(mean_diff < 0.75);
    }
    return 0;
}



int test_app_offscreen_two_panel_points_light_both_halves(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 96, 64, 0);
    AT(figure != NULL);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    AT(left != NULL);
    AT(right != NULL);

    DvzVisual* left_visual = dvz_point(scene, 0);
    DvzVisual* right_visual = dvz_point(scene, 0);
    AT(left_visual != NULL);
    AT(right_visual != NULL);

    float position[3] = {0.0f, 0.0f, 0.0f};
    DvzColor red = {255, 32, 32, 255};
    DvzColor green = {32, 255, 32, 255};
    float size = 24.0f;

    AT(dvz_visual_set_data(left_visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(left_visual, "color", &red, 1) == 0);
    AT(dvz_visual_set_data(left_visual, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(left, left_visual, NULL) == 0);

    AT(dvz_visual_set_data(right_visual, "position", position, 1) == 0);
    AT(dvz_visual_set_data(right_visual, "color", &green, 1) == 0);
    AT(dvz_visual_set_data(right_visual, "size", &size, 1) == 0);
    AT(dvz_panel_add_visual(right, right_visual, NULL) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_two_panel_points_light_both_halves skipped: GPU context "
                 "creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 96, 64);
    AT(win != NULL);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t red_count = 0;
    uint32_t green_count = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        AT(width == 96);
        AT(height == 64);

        red_count = 0;
        green_count = 0;
        for (uint32_t y = 0; y < height; y++)
        {
            for (uint32_t x = 0; x < width; x++)
            {
                uint8_t* pixel = &rgba[4 * (y * width + x)];
                if (pixel[0] > 150 && pixel[0] > pixel[1] + 40)
                    red_count++;
                if (pixel[1] > 150 && pixel[1] > pixel[0] + 40)
                    green_count++;
            }
        }
        dvz_free(rgba);
        if (red_count > 0 && green_count > 0)
            break;
    }
    AT(red_count > 0);
    AT(green_count > 0);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_marker_query_selection_preserves_vertical_orientation(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));

    DvzVisual* marker = dvz_marker(scene, 0);
    AT(marker != NULL);
    dvz_visual_set_query_capabilities(marker, DVZ_QUERY_CAPABILITY_ITEM);

    vec3 positions[2] = {
        {0.0f, -0.50f, 0.0f},
        {0.0f, +0.50f, 0.0f},
    };
    DvzColor colors[2] = {
        {80, 120, 220, 255},
        {80, 120, 220, 255},
    };
    float sizes[2] = {18.0f, 18.0f};
    float angles[2] = {0.0f, 0.0f};
    uint32_t shapes[2] = {DVZ_MARKER_SHAPE_DISC, DVZ_MARKER_SHAPE_DISC};
    AT(dvz_visual_set_data(marker, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(marker, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(marker, "size", sizes, 2) == 0);
    AT(dvz_visual_set_data(marker, "angle", angles, 2) == 0);
    AT(dvz_visual_set_data(marker, "shape", shapes, 2) == 0);
    AT(dvz_panel_add_visual(panel, marker, NULL) == 0);

    DvzSelection* selection = dvz_selection(
        scene, &(DvzSelectionDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSelectionDesc),
                   .mode = DVZ_SELECT_TOGGLE,
                   .target = DVZ_SCENE_TARGET_ITEM,
               });
    AT(selection != NULL);
    DvzSelectionVisualStyle selection_style = dvz_selection_visual_style();
    selection_style.selected_visual_flags = DVZ_ITEM_STATE_VISUAL_TINT;
    selection_style.selected_tint = (DvzColor){255, 220, 20, 255};
    selection_style.selected_tint_mix = 1.0f;
    selection_style.unselected_visual_flags = DVZ_ITEM_STATE_VISUAL_NONE;
    AT(dvz_selection_set_visual_style(selection, &selection_style) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_marker_query_selection_preserves_vertical_orientation "
                 "skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    DvzQueryRequest request = dvz_query_request();
    request.request_id = 42;
    request.target = DVZ_SCENE_TARGET_ITEM;
    request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
    AT(dvz_panel_query_px(panel, 32.0, 48.0, &request) == 0);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(scene, &result));
    AT(!dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 42);
    AT(result.hit);
    AT(result.visual_id == dvz_visual_id(marker));
    AT(result.visual_family == DVZ_SCENE_VISUAL_FAMILY_MARKER);
    AT(result.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(result.resolved_id == 0);
    AT(dvz_selection_apply_query(selection, &result) == 0);
    DvzVisualDataView state_view = {0};
    AT(dvz_visual_data(marker, "item_state", &state_view) == 0);
    AT(state_view.item_count == 2);
    const uint32_t* item_state = (const uint32_t*)state_view.data;
    ANN(item_state);
    AT(item_state[0] == DVZ_ITEM_STATE_SELECTED);
    AT(item_state[1] == DVZ_ITEM_STATE_NONE);

    uint32_t top_yellow = 0;
    uint32_t bottom_yellow = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        AT(width == 64);
        AT(height == 64);

        top_yellow = _app_yellow_count_in_rows(rgba, width, height, 0, height / 2);
        bottom_yellow = _app_yellow_count_in_rows(rgba, width, height, height / 2, height);
        dvz_free(rgba);
        if (bottom_yellow > 0)
            break;
    }
    AT(bottom_yellow > 0);
    AT(bottom_yellow > top_yellow);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_pixel_query_selection_preserves_vertical_orientation(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255));

    DvzVisual* pixel = dvz_pixel(scene, 0);
    AT(pixel != NULL);
    dvz_visual_set_query_capabilities(pixel, DVZ_QUERY_CAPABILITY_ITEM);

    vec3 positions[2] = {
        {0.0f, -0.50f, 0.0f},
        {0.0f, +0.50f, 0.0f},
    };
    DvzColor colors[2] = {
        {80, 120, 220, 255},
        {80, 120, 220, 255},
    };
    float sizes[2] = {18.0f, 18.0f};
    AT(dvz_visual_set_data(pixel, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(pixel, "color", colors, 2) == 0);
    AT(dvz_visual_set_data(pixel, "size", sizes, 2) == 0);
    AT(dvz_panel_add_visual(panel, pixel, NULL) == 0);

    DvzSelection* selection = dvz_selection(
        scene, &(DvzSelectionDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSelectionDesc),
                   .mode = DVZ_SELECT_TOGGLE,
                   .target = DVZ_SCENE_TARGET_ITEM,
               });
    AT(selection != NULL);
    DvzSelectionVisualStyle selection_style = dvz_selection_visual_style();
    selection_style.selected_visual_flags = DVZ_ITEM_STATE_VISUAL_TINT;
    selection_style.selected_tint = (DvzColor){255, 220, 20, 255};
    selection_style.selected_tint_mix = 1.0f;
    selection_style.unselected_visual_flags = DVZ_ITEM_STATE_VISUAL_NONE;
    AT(dvz_selection_set_visual_style(selection, &selection_style) == 0);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_pixel_query_selection_preserves_vertical_orientation "
                 "skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    DvzQueryRequest request = dvz_query_request();
    request.request_id = 43;
    request.target = DVZ_SCENE_TARGET_ITEM;
    request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
    AT(dvz_panel_query_px(panel, 32.0, 48.0, &request) == 0);
    AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(scene, &result));
    AT(!dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 43);
    AT(result.hit);
    AT(result.visual_id == dvz_visual_id(pixel));
    AT(result.visual_family == DVZ_SCENE_VISUAL_FAMILY_PIXEL);
    AT(result.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(result.resolved_id == 0);
    AT(dvz_selection_apply_query(selection, &result) == 0);
    DvzVisualDataView state_view = {0};
    AT(dvz_visual_data(pixel, "item_state", &state_view) == 0);
    AT(state_view.item_count == 2);
    const uint32_t* item_state = (const uint32_t*)state_view.data;
    ANN(item_state);
    AT(item_state[0] == DVZ_ITEM_STATE_SELECTED);
    AT(item_state[1] == DVZ_ITEM_STATE_NONE);

    uint32_t top_yellow = 0;
    uint32_t bottom_yellow = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        AT(dvz_view_render_once(win) == DVZ_CANVAS_FRAME_READY);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        AT(width == 64);
        AT(height == 64);

        top_yellow = _app_yellow_count_in_rows(rgba, width, height, 0, height / 2);
        bottom_yellow = _app_yellow_count_in_rows(rgba, width, height, height / 2, height);
        dvz_free(rgba);
        if (bottom_yellow > 0)
            break;
    }
    AT(bottom_yellow > 0);
    AT(bottom_yellow > top_yellow);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_offscreen_clear_color(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    /* Scene with NO visuals — all pixels should show the clear color. */
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanelDesc desc = {0.0f, 0.0f, 1.0f, 1.0f};
    DvzPanel* panel = dvz_panel(figure, &desc);
    (void)panel;
    AT(panel != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_clear_color skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);

    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
    ANN(rgba);

    /* Default clear color is linear (0.05, 0.05, 0.08, 1.0), encoded by the SRGB target. */
    uint32_t bright_count = 0;
    for (uint32_t i = 0; i < width * height; i++)
    {
        uint8_t* px = &rgba[4 * i];
        if (px[0] > 96 || px[1] > 96 || px[2] > 112)
            bright_count++;
    }
    AT(bright_count == 0);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure semantic mid-gray RGBA8 colors read back as standard sRGB u8 screenshots.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_midgray_srgb_readback(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor midgray = {128, 128, 128, 255};
    DvzVisual* visual = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.0f, midgray, DVZ_ALPHA_OPAQUE, false);
    AT(visual != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_midgray_srgb_readback skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
    }
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(center[0] >= 108 && center[0] <= 148);
    AT(center[1] >= 108 && center[1] <= 148);
    AT(center[2] >= 108 && center[2] <= 148);
    AT(center[0] > 80 && center[1] > 80 && center[2] > 80);
    AT(center[0] < 168 && center[1] < 168 && center[2] < 168);
    AT(center[3] >= 240);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure legacy display-space colors are not encoded again by an SRGB offscreen target.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_legacy_srgb_blend_readback(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    AT(dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) == DVZ_OK);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor display_red = {230, 57, 70, 255};
    DvzVisual* visual = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.0f, display_red, DVZ_ALPHA_OPAQUE, false);
    AT(visual != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_legacy_srgb_blend_readback skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
    }
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(center[0] >= 215 && center[0] <= 245);
    AT(center[1] >= 45 && center[1] <= 75);
    AT(center[2] >= 55 && center[2] <= 85);
    AT(center[1] < 100);
    AT(center[3] >= 240);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure legacy output into an external sRGB target is decoded once by the final pass.
 *
 * Offscreen and GLFW views force a UNORM canvas for legacy figures, but external surfaces keep
 * the host format, which is often sRGB. This reproduces that case natively: the view canvas is
 * created as R8G8B8A8_SRGB for a linear figure, then the figure switches to legacy blending.
 * Display bytes must read back unchanged and 50% red over white must blend in display space.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_legacy_external_srgb_target(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor white = {255, 255, 255, 255};
    DvzColor grey = {128, 128, 128, 255};
    DvzColor red = {255, 0, 0, 128};
    AT(_app_primitive_add_quad(
           scene, panel, -1.0f, 1.0f, -1.0f, 1.0f, 0.0f, white, DVZ_ALPHA_OPAQUE, false) != NULL);
    AT(_app_primitive_add_quad(
           scene, panel, -0.9f, -0.1f, -0.5f, 0.5f, 0.0f, grey, DVZ_ALPHA_OPAQUE, false) != NULL);
    AT(_app_primitive_add_quad(
           scene, panel, 0.1f, 0.9f, -0.5f, 0.5f, 0.0f, red, DVZ_ALPHA_BLENDED, false) != NULL);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_legacy_external_srgb_target skipped: GPU context creation "
                 "failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    // A linear figure keeps the default sRGB canvas format, like an external sRGB surface.
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);
    AT(dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) == DVZ_OK);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
    }
    AT(dvz_canvas_frame_format(canvas) == VK_FORMAT_R8G8B8A8_SRGB);
    AT(width == 64);
    AT(height == 64);

    const uint8_t* g = _pixel_at(rgba, width, height, 16, 32);
    const uint8_t* r = _pixel_at(rgba, width, height, 48, 32);
    const uint8_t* w = _pixel_at(rgba, width, height, 32, 4);
    log_info(
        "legacy external sRGB: grey (%u,%u,%u) red (%u,%u,%u) white (%u,%u,%u)", g[0], g[1], g[2],
        r[0], r[1], r[2], w[0], w[1], w[2]);
    // Display bytes are written once: no second sRGB encode (grey would read about 188).
    for (uint32_t c = 0; c < 3; c++)
    {
        AT(g[c] >= 126 && g[c] <= 130);
        AT(w[c] >= 253);
    }
    // Legacy blending happens on display values: (255, 127, 127), not linear (255, 188, 188).
    AT(r[0] >= 253);
    AT(r[1] >= 124 && r[1] <= 130);
    AT(r[2] >= 124 && r[2] <= 130);
    AT(g[3] >= 250 && r[3] >= 250 && w[3] >= 250);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure explicit linear-color RGBA8 fields are not decoded as sRGB textures.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_linear_color_field_not_decoded(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    vec3 positions[4] = {
        {-0.95f, -0.95f, 0.0f},
        {-0.95f, 0.95f, 0.0f},
        {0.95f, -0.95f, 0.0f},
        {0.95f, 0.95f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    AT(dvz_visual_set_data(image, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_COLOR,
                   .color_role = DVZ_COLOR_ROLE_LINEAR_COLOR,
                   .width = 2,
                   .height = 2,
                   .depth = 1,
               });
    ANN(field);
    DvzColor pixels[4] = {
        {128, 128, 128, 255},
        {128, 128, 128, 255},
        {128, 128, 128, 255},
        {128, 128, 128, 255},
    };
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                      .data = pixels,
                      .bytes_per_row = 2 * sizeof(DvzColor),
                      .rows_per_image = 2,
                  }) == DVZ_OK);
    AT(dvz_visual_set_field(image, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzColor expected =
        dvz_color_from_linear(dvz_colorf(128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_linear_color_field_not_decoded skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
    }
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(abs((int)center[0] - (int)expected.r) <= 16);
    AT(abs((int)center[1] - (int)expected.g) <= 16);
    AT(abs((int)center[2] - (int)expected.b) <= 16);
    AT(center[0] > 160 && center[1] > 160 && center[2] > 160);
    AT(center[3] >= 240);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure source-over alpha compositing uses linear RGB over a nonblack background.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_alpha_over_nonblack_linear(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor dst = {64, 64, 64, 255};
    DvzColor src = {192, 32, 32, 128};
    DvzVisual* background = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.0f, dst, DVZ_ALPHA_OPAQUE, false);
    DvzVisual* foreground = _app_primitive_add_quad(
        scene, panel, -0.75f, 0.75f, -0.75f, 0.75f, 0.0f, src, DVZ_ALPHA_BLENDED, false);
    AT(background != NULL);
    AT(foreground != NULL);

    DvzColorf dst_linear = dvz_color_to_linear(dst);
    DvzColorf src_linear = dvz_color_to_linear(src);
    float alpha = src_linear.a;
    DvzColor expected = dvz_color_from_linear(dvz_colorf(
        src_linear.r * alpha + dst_linear.r * (1.0f - alpha),
        src_linear.g * alpha + dst_linear.g * (1.0f - alpha),
        src_linear.b * alpha + dst_linear.b * (1.0f - alpha), 1.0f));

    uint8_t naive_r =
        (uint8_t)((uint32_t)src.r * src.a / 255u + (uint32_t)dst.r * (255u - src.a) / 255u);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_alpha_over_nonblack_linear skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
    }
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(abs((int)center[0] - (int)expected.r) <= 12);
    AT(abs((int)center[1] - (int)expected.g) <= 12);
    AT(abs((int)center[2] - (int)expected.b) <= 12);
    AT(abs((int)center[0] - (int)naive_r) > 10);
    AT(center[3] >= 240);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure custom colormap RGBA8 entries are decoded before linear alpha blending.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_app_offscreen_colormap_srgb_lut_linear_blend(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor dst = {64, 64, 64, 255};
    DvzColor src = {192, 32, 32, 128};
    DvzVisual* background = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.0f, dst, DVZ_ALPHA_OPAQUE, false);
    AT(background != NULL);

    DvzScale* scale = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CONTINUOUS});
    AT(scale != NULL);
    dvz_scale_set_domain(scale, 0.0, 1.0);

    DvzColor colors[2] = {src, src};
    DvzColormap* colormap = dvz_colormap_custom(scene, "srgb-linear-blend", colors, 2);
    AT(colormap != NULL);
    dvz_scale_set_colormap(scale, colormap);

    DvzVisual* image = dvz_image(scene, 0);
    AT(image != NULL);
    vec3 positions[4] = {
        {-0.75f, -0.75f, 0.0f},
        {-0.75f, 0.75f, 0.0f},
        {0.75f, -0.75f, 0.0f},
        {0.75f, 0.75f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    float values[4 * 4];
    for (uint32_t i = 0; i < 16; i++)
        values[i] = 0.5f;

    AT(dvz_visual_set_data(image, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(dvz_visual_set_scale(image, "color", scale) == 0);
    AT(_scene_visual_set_texture_r32f(image, values, 4, 4, 4u * 4u * sizeof(float)) == 0);
    AT(dvz_visual_set_alpha_mode(image, DVZ_ALPHA_BLENDED) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzColorf dst_linear = dvz_color_to_linear(dst);
    DvzColorf src_linear = dvz_color_to_linear(src);
    float alpha = src_linear.a;
    DvzColor expected = dvz_color_from_linear(dvz_colorf(
        src_linear.r * alpha + dst_linear.r * (1.0f - alpha),
        src_linear.g * alpha + dst_linear.g * (1.0f - alpha),
        src_linear.b * alpha + dst_linear.b * (1.0f - alpha), 1.0f));

    uint8_t naive_r =
        (uint8_t)((uint32_t)src.r * src.a / 255u + (uint32_t)dst.r * (255u - src.a) / 255u);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_colormap_srgb_lut_linear_blend skipped: GPU context creation "
                 "failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
    }
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(abs((int)center[0] - (int)expected.r) <= 12);
    AT(abs((int)center[1] - (int)expected.g) <= 12);
    AT(abs((int)center[2] - (int)expected.b) <= 12);
    AT(abs((int)center[0] - (int)naive_r) > 10);
    AT(center[3] >= 240);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_capture_rejects_wrong_dimensions(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanelDesc desc = {0.0f, 0.0f, 1.0f, 1.0f};
    DvzPanel* panel = dvz_panel(figure, &desc);
    AT(panel != NULL);
    (void)panel;

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_capture_rejects_wrong_dimensions skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    /* Ask for a dimension that doesn't match the 64x64 offscreen canvas. */
    uint8_t buf[128 * 128 * 4];
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_canvas_capture_rgba_into(canvas, 128, 128, buf, sizeof(buf)) != 0);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


int test_app_capture_rejects_undersized_buffer(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanelDesc desc = {0.0f, 0.0f, 1.0f, 1.0f};
    DvzPanel* panel = dvz_panel(figure, &desc);
    AT(panel != NULL);
    (void)panel;

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_capture_rejects_undersized_buffer skipped: GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    AT(win != NULL);
    dvz_app_run(app, 1);

    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    /* Buffer is one byte short of the required 64*64*4 bytes. */
    size_t required = 64 * 64 * 4;
    uint8_t* buf = dvz_malloc(required - 1);
    ANN(buf);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_canvas_capture_rgba_into(canvas, 64, 64, buf, required - 1) != 0);
    dvz_free(buf);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure a retained volume visual renders a sampled 3D field into an offscreen app frame.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_slice_renders_field(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint8_t voxels[8] = {255, 255, 255, 255, 255, 255, 255, 255};
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2,
                      .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_volume_slice_renders_field skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t white_count = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        white_count = 0;
        for (uint32_t i = 0; i < width * height; i++)
        {
            const uint8_t* px = &rgba[4 * i];
            if (px[0] > 220 && px[1] > 220 && px[2] > 220)
                white_count++;
        }
        dvz_free(rgba);
        if (white_count > (width * height) / 2)
            break;
    }
    AT(white_count > 64 * 64 / 2);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure RGBA8 volume color fields are decoded before source-over blending.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_rgba_srgb_linear_blend(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzColor dst = {64, 64, 64, 255};
    DvzColor src = {192, 32, 32, 128};
    DvzVisual* background = _app_primitive_add_quad(
        scene, panel, -0.95f, 0.95f, -0.95f, 0.95f, 0.0f, dst, DVZ_ALPHA_OPAQUE, false);
    AT(background != NULL);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_COLOR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    DvzColor voxels[8] = {0};
    for (uint32_t i = 0; i < 8; i++)
        voxels[i] = src;
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                      .data = voxels,
                      .bytes_per_row = 2 * sizeof(DvzColor),
                      .rows_per_image = 2,
                  }) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_SLICE) == 0);
    AT(dvz_visual_set_alpha_mode(volume, DVZ_ALPHA_BLENDED) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    DvzColorf dst_linear = dvz_color_to_linear(dst);
    DvzColorf src_linear = dvz_color_to_linear(src);
    float alpha = src_linear.a;
    DvzColor expected = dvz_color_from_linear(dvz_colorf(
        src_linear.r * alpha + dst_linear.r * (1.0f - alpha),
        src_linear.g * alpha + dst_linear.g * (1.0f - alpha),
        src_linear.b * alpha + dst_linear.b * (1.0f - alpha), 1.0f));
    uint8_t naive_r =
        (uint8_t)((uint32_t)src.r * src.a / 255u + (uint32_t)dst.r * (255u - src.a) / 255u);

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_volume_rgba_srgb_linear_blend skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
    }
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    AT(abs((int)center[0] - (int)expected.r) <= 16);
    AT(abs((int)center[1] - (int)expected.g) <= 16);
    AT(abs((int)center[2] - (int)expected.b) <= 16);
    AT(abs((int)center[0] - (int)naive_r) > 10);
    AT(center[3] >= 240);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure MIP volume rendering traverses the 3D field instead of sampling only the middle slice.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_mip_renders_bright_slice(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 4,
               });
    ANN(field);
    const uint8_t voxels[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255,
    };
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2,
                      .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_MIP) == 0);
    AT(dvz_volume_set_step_count(volume, 16) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_volume_mip_renders_bright_slice skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t white_count = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        white_count = 0;
        for (uint32_t i = 0; i < width * height; i++)
        {
            const uint8_t* px = &rgba[4 * i];
            if (px[0] > 220 && px[1] > 220 && px[2] > 220)
                white_count++;
        }
        dvz_free(rgba);
        if (white_count > (width * height) / 2)
            break;
    }
    AT(white_count > 64 * 64 / 2);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure composite volume rendering accumulates scalar density through the 3D field.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_composite_renders_field(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint8_t voxels[8] = {255, 255, 255, 255, 255, 255, 255, 255};
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2,
                      .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_COMPOSITE) == 0);
    AT(dvz_volume_set_step_count(volume, 64) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_volume_composite_renders_field skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t bright_count = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        bright_count = 0;
        for (uint32_t i = 0; i < width * height; i++)
        {
            const uint8_t* px = &rgba[4 * i];
            if (px[0] > 120 && px[1] > 120 && px[2] > 120)
                bright_count++;
        }
        dvz_free(rgba);
        if (bright_count > (width * height) / 2)
            break;
    }
    AT(bright_count > 64 * 64 / 2);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure composite label-volume rendering displays categorical colors.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_label_composite_renders_category(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R16_UINT,
                   .semantic = DVZ_FIELD_SEMANTIC_LABEL,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint16_t labels[8] = {2, 2, 2, 2, 2, 2, 2, 2};
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                      .data = labels,
                      .bytes_per_row = 2 * sizeof(uint16_t),
                      .rows_per_image = 2,
                  }) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);

    DvzScale* scale = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CATEGORICAL});
    ANN(scale);
    DvzScaleCategory category = {
        .category_id = 2,
        .order = 0,
        .label = "green",
        .color = {0, 255, 0, 255},
    };
    AT(dvz_scale_set_categories(scale, &category, 1) == DVZ_OK);
    AT(dvz_visual_set_scale(volume, "labels", scale) == 0);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_COMPOSITE) == 0);
    AT(dvz_volume_set_step_count(volume, 16) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_volume_label_composite_renders_category skipped: GPU context "
                 "failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t green_count = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        green_count = 0;
        for (uint32_t i = 0; i < width * height; i++)
        {
            const uint8_t* px = &rgba[4 * i];
            if (px[1] > 180 && px[0] < 80 && px[2] < 80)
                green_count++;
        }
        dvz_free(rgba);
        if (green_count > (width * height) / 2)
            break;
    }
    AT(green_count > 64 * 64 / 2);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure composite label-volume rendering displays sparse categorical ids through the lookup
 * buffer.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_label_composite_renders_sparse_category(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R32_UINT,
                   .semantic = DVZ_FIELD_SEMANTIC_LABEL,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint32_t labels[8] = {70000, 70000, 70000, 70000, 70000, 70000, 70000, 70000};
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                      .data = labels,
                      .bytes_per_row = 2 * sizeof(uint32_t),
                      .rows_per_image = 2,
                  }) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);

    DvzScale* scale = dvz_scale(
        scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CATEGORICAL});
    ANN(scale);
    DvzScaleCategory category = {
        .category_id = 70000,
        .order = 0,
        .label = "magenta",
        .color = {255, 0, 255, 255},
    };
    AT(dvz_scale_set_categories(scale, &category, 1) == DVZ_OK);
    AT(dvz_visual_set_scale(volume, "labels", scale) == 0);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_COMPOSITE) == 0);
    AT(dvz_volume_set_step_count(volume, 16) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn("test_app_offscreen_volume_label_composite_renders_sparse_category skipped: GPU "
                 "context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t magenta_count = 0;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);

        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
        magenta_count = 0;
        for (uint32_t i = 0; i < width * height; i++)
        {
            const uint8_t* px = &rgba[4 * i];
            if (px[0] > 180 && px[2] > 180 && px[1] < 80)
                magenta_count++;
        }
        dvz_free(rgba);
        if (magenta_count > (width * height) / 2)
            break;
    }
    AT(magenta_count > 64 * 64 / 2);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Render the deterministic volume-occlusion fixture and return region sums.
 *
 * @param suite test context used for shared app resources
 * @param mode occlusion mode used by the fixture
 * @param perspective_camera whether to attach a perspective camera to the panel
 * @param clipped_occluder whether to restrict the volume occluder to one screen side
 * @return captured image sums, or skipped=true when no app context is available
 */
static AppVolumeOcclusionCapture _app_volume_occlusion_capture(
    TstContext* suite, AppVolumeOcclusionMode mode, bool perspective_camera, bool clipped_occluder)
{
    ANN(suite);
    AppVolumeOcclusionCapture out = {0};
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return out;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    if (figure == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    if (panel == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    if (perspective_camera)
    {
        DvzCameraDesc camera_desc = dvz_camera_desc();
        camera_desc.view.eye[0] = 0.5f;
        camera_desc.view.eye[1] = 0.5f;
        camera_desc.view.eye[2] = 3.0f;
        camera_desc.view.target[0] = 0.5f;
        camera_desc.view.target[1] = 0.5f;
        camera_desc.view.target[2] = 0.5f;
        camera_desc.projection.fov_y = GLM_PI_4f;
        if (dvz_panel_set_camera_desc(panel, &camera_desc) != 0)
        {
            dvz_scene_destroy(scene);
            return out;
        }
    }
    else
    {
        DvzCameraDesc camera_desc = dvz_camera_desc();
        camera_desc.view.eye[0] = 0.5f;
        camera_desc.view.eye[1] = 0.5f;
        camera_desc.view.eye[2] = 3.0f;
        camera_desc.view.target[0] = 0.5f;
        camera_desc.view.target[1] = 0.5f;
        camera_desc.view.target[2] = 0.5f;
        camera_desc.projection.type = DVZ_CAMERA_ORTHOGRAPHIC;
        camera_desc.projection.ortho_height = 1.0f;
        if (dvz_panel_set_camera_desc(panel, &camera_desc) != 0)
        {
            dvz_scene_destroy(scene);
            return out;
        }
    }

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 4,
               });
    if (field == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    const uint8_t voxels[16] = {
        255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    };
    if (dvz_sampled_field_set_data(
            field, &(DvzFieldDataView){
                       DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels,
                       .bytes_per_row = 2, .rows_per_image = 2}) != DVZ_OK)
    {
        dvz_scene_destroy(scene);
        return out;
    }

    DvzVisual* volume = dvz_volume(scene, 0);
    DvzVisual* slice = dvz_volume(scene, 0);
    if (volume == NULL || slice == NULL)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    double occluder_bounds_min[3] = {0.0, 0.0, 0.0};
    double occluder_bounds_max[3] = {0.52, 1.0, 1.0};
    if (dvz_visual_set_field(volume, "field", field) != DVZ_OK ||
        dvz_visual_set_field(slice, "field", field) != DVZ_OK ||
        dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_MIP) != 0 ||
        dvz_volume_set_step_count(volume, 16) != 0 || dvz_volume_set_opacity(volume, 0.15f) != 0 ||
        (clipped_occluder &&
         dvz_volume_set_bounds(volume, occluder_bounds_min, occluder_bounds_max) != 0) ||
        dvz_visual_set_alpha_mode(volume, DVZ_ALPHA_BLENDED) != 0 ||
        dvz_volume_set_render_mode(slice, DVZ_VOLUME_RENDER_SLICE) != 0 ||
        dvz_volume_set_slice_axis(slice, DVZ_VOLUME_AXIS_Z) != 0 ||
        dvz_volume_set_slice_position(slice, 0.90) != 0 ||
        dvz_volume_set_opacity(slice, 0.55f) != 0 ||
        dvz_visual_set_alpha_mode(slice, DVZ_ALPHA_BLENDED) != 0 ||
        dvz_visual_set_volume_occluded(slice, true) != 0 ||
        dvz_visual_set_scene_occluded(slice, true) != 0 ||
        dvz_visual_set_scene_occluder(volume, true) != 0 ||
        dvz_panel_add_visual(panel, volume, NULL) != 0 ||
        dvz_panel_add_visual(panel, slice, NULL) != 0)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    if (mode == APP_VOLUME_OCCLUSION_MODE_VOLUME &&
        dvz_panel_set_volume_occluder(
            panel, volume,
            &(DvzVolumeOcclusionDesc){
                DVZ_STRUCT_INIT_FIELDS(DvzVolumeOcclusionDesc),
                .enabled = true,
                .alpha_threshold = 0.005f,
                .fade_distance = 0.02f,
                .occluded_alpha = 0.05f,
            }) != 0)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    if (mode == APP_VOLUME_OCCLUSION_MODE_SCENE &&
        dvz_panel_set_scene_occlusion(
            panel, &(DvzSceneOcclusionDesc){
                       DVZ_STRUCT_INIT_FIELDS(DvzSceneOcclusionDesc),
                       .enabled = true,
                       .depth_bias = 0.0f,
                       .soft_edge = 0.02f,
                       .hidden_alpha = 0.05f,
                   }) != 0)
    {
        dvz_scene_destroy(scene);
        return out;
    }
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_scene_destroy(scene);
        return out;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    if (win == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return out;
    }
    DvzCanvas* canvas = dvz_view_canvas(win);
    if (canvas == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return out;
    }

    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        out.width = 0;
        out.height = 0;
        if (dvz_canvas_capture_rgba(canvas, &out.width, &out.height, &rgba) != 0)
        {
            out.skipped = true;
            out.skip_reason = "app offscreen capture unavailable";
            dvz_app_destroy(app);
            dvz_scene_destroy(scene);
            return out;
        }
    }
    if (rgba != NULL && out.width == 64 && out.height == 64)
    {
        out.total_sum = _app_rgb_sum(rgba, out.width * out.height);
        out.left_sum = _app_rgb_region_sum(rgba, out.width, out.height, 12, 24, 24, 40);
        out.right_sum = _app_rgb_region_sum(rgba, out.width, out.height, 40, 24, 52, 40);
    }

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return out;
}


/**
 * Ensure volume-occluded slices render dimmer with an active volume occlusion pass.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_occlusion_slice_renders(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppVolumeOcclusionCapture disabled =
        _app_volume_occlusion_capture(suite, APP_VOLUME_OCCLUSION_MODE_DISABLED, false, false);
    if (disabled.skipped)
    {
        log_warn("test_app_offscreen_volume_occlusion_slice_renders skipped: GPU context failed");
        tst_skip(suite, disabled.skip_reason);
        return 0;
    }
    AppVolumeOcclusionCapture enabled =
        _app_volume_occlusion_capture(suite, APP_VOLUME_OCCLUSION_MODE_VOLUME, false, false);
    if (enabled.skipped)
    {
        log_warn("test_app_offscreen_volume_occlusion_slice_renders skipped: GPU context failed");
        tst_skip(suite, enabled.skip_reason);
        return 0;
    }

    AT(disabled.width == 64);
    AT(disabled.height == 64);
    AT(enabled.width == 64);
    AT(enabled.height == 64);
    AT(disabled.total_sum > 64 * 64 * 24);
    AT(enabled.total_sum > 64 * 64 * 24);
    AT(disabled.left_sum > 0);
    AT(disabled.right_sum > 0);
    AT(enabled.left_sum > 0);
    AT(enabled.right_sum > 0);
    AT(enabled.total_sum + 64ull * 64ull * 24ull < disabled.total_sum);
    AT(enabled.left_sum + 12ull * 16ull * 24ull < disabled.left_sum);
    AT(enabled.right_sum + 12ull * 16ull * 24ull < disabled.right_sum);
    return 0;
}


/**
 * Ensure volume occlusion affects only the screen region covered by a clipped occluder.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_occlusion_region_delta(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppVolumeOcclusionCapture disabled =
        _app_volume_occlusion_capture(suite, APP_VOLUME_OCCLUSION_MODE_DISABLED, false, true);
    if (disabled.skipped)
    {
        log_warn("test_app_offscreen_volume_occlusion_region_delta skipped: GPU context failed");
        tst_skip(suite, disabled.skip_reason);
        return 0;
    }
    AppVolumeOcclusionCapture enabled =
        _app_volume_occlusion_capture(suite, APP_VOLUME_OCCLUSION_MODE_VOLUME, false, true);
    if (enabled.skipped)
    {
        log_warn("test_app_offscreen_volume_occlusion_region_delta skipped: GPU context failed");
        tst_skip(suite, enabled.skip_reason);
        return 0;
    }

    AT(disabled.width == 64);
    AT(disabled.height == 64);
    AT(enabled.width == 64);
    AT(enabled.height == 64);
    AT(disabled.left_sum > 0);
    AT(disabled.right_sum > 0);
    AT(enabled.left_sum > 0);
    AT(enabled.right_sum > 0);

    uint64_t left_delta =
        disabled.left_sum > enabled.left_sum ? disabled.left_sum - enabled.left_sum : 0;
    uint64_t right_delta =
        disabled.right_sum > enabled.right_sum ? disabled.right_sum - enabled.right_sum : 0;
    uint64_t strong_delta = 12ull * 16ull * 24ull;
    uint64_t weak_delta = 12ull * 16ull * 8ull;
    AT(left_delta > strong_delta || right_delta > strong_delta);
    AT(left_delta < weak_delta || right_delta < weak_delta);
    return 0;
}


/**
 * Ensure volume occlusion remains visible when rendered through a perspective camera.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_occlusion_perspective_camera(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppVolumeOcclusionCapture disabled =
        _app_volume_occlusion_capture(suite, APP_VOLUME_OCCLUSION_MODE_DISABLED, true, false);
    if (disabled.skipped)
    {
        log_warn(
            "test_app_offscreen_volume_occlusion_perspective_camera skipped: GPU context failed");
        tst_skip(suite, disabled.skip_reason);
        return 0;
    }
    AppVolumeOcclusionCapture enabled =
        _app_volume_occlusion_capture(suite, APP_VOLUME_OCCLUSION_MODE_VOLUME, true, false);
    if (enabled.skipped)
    {
        log_warn(
            "test_app_offscreen_volume_occlusion_perspective_camera skipped: GPU context failed");
        tst_skip(suite, enabled.skip_reason);
        return 0;
    }

    AT(disabled.width == 64);
    AT(disabled.height == 64);
    AT(enabled.width == 64);
    AT(enabled.height == 64);
    AT(disabled.total_sum > 64 * 64 * 24);
    AT(enabled.total_sum > 64 * 64 * 24);
    AT(enabled.total_sum + 64ull * 64ull * 12ull < disabled.total_sum);
    return 0;
}


/**
 * Ensure generic scene occlusion dims volume slices when the occluder is a volume.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_slice_scene_occlusion_dimming(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    AppVolumeOcclusionCapture disabled =
        _app_volume_occlusion_capture(suite, APP_VOLUME_OCCLUSION_MODE_DISABLED, false, false);
    if (disabled.skipped)
    {
        log_warn(
            "test_app_offscreen_volume_slice_scene_occlusion_dimming skipped: GPU context failed");
        tst_skip(suite, disabled.skip_reason);
        return 0;
    }
    AppVolumeOcclusionCapture enabled =
        _app_volume_occlusion_capture(suite, APP_VOLUME_OCCLUSION_MODE_SCENE, false, false);
    if (enabled.skipped)
    {
        log_warn(
            "test_app_offscreen_volume_slice_scene_occlusion_dimming skipped: GPU context failed");
        tst_skip(suite, enabled.skip_reason);
        return 0;
    }

    AT(disabled.width == 64);
    AT(disabled.height == 64);
    AT(enabled.width == 64);
    AT(enabled.height == 64);
    AT(disabled.total_sum > 64 * 64 * 24);
    AT(enabled.total_sum > 64 * 64 * 24);
    if (!(enabled.total_sum + 64ull * 64ull * 12ull < disabled.total_sum))
    {
        log_error(
            "volume slice scene occlusion dimming failed: disabled=%" PRIu64 " enabled=%" PRIu64
            " threshold=%" PRIu64,
            disabled.total_sum, enabled.total_sum, 64ull * 64ull * 12ull);
        return 1;
    }
    return 0;
}


/**
 * Ensure toggling a hidden mesh into a scene occluder keeps retained volume bindings valid.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_slice_mesh_scene_occlusion_toggle(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 4,
               });
    ANN(field);
    const uint8_t voxels[16] = {
        255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    };
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2,
                      .rows_per_image = 2}) == DVZ_OK);

    DvzVisual* volume = dvz_volume(scene, 0);
    DvzVisual* slice = dvz_volume(scene, 0);
    DvzVisual* mesh = dvz_mesh(scene, 0);
    ANN(volume);
    ANN(slice);
    ANN(mesh);

    vec3 positions[4] = {
        {-0.5f, -0.5f, 0.1f},
        {+0.5f, -0.5f, 0.1f},
        {-0.5f, +0.5f, 0.1f},
        {+0.5f, +0.5f, 0.1f},
    };
    vec3 normals[4] = {
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
    };
    DvzColor colors[4] = {
        {255, 64, 64, 255},
        {255, 64, 64, 255},
        {255, 64, 64, 255},
        {255, 64, 64, 255},
    };
    DvzIndex indices[6] = {0, 1, 2, 2, 1, 3};
    DvzSceneBuffer* index_buffer = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX,
                   .stride = sizeof(DvzIndex),
               });
    ANN(index_buffer);
    AT(dvz_scene_buffer_set_data(index_buffer, indices, sizeof(indices)) == DVZ_OK);

    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_visual_set_field(slice, "field", field) == DVZ_OK);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_COMPOSITE) == 0);
    AT(dvz_volume_set_step_count(volume, 16) == 0);
    AT(dvz_volume_set_opacity(volume, 0.15f) == 0);
    AT(dvz_visual_set_alpha_mode(volume, DVZ_ALPHA_BLENDED) == 0);
    AT(dvz_volume_set_render_mode(slice, DVZ_VOLUME_RENDER_SLICE) == 0);
    AT(dvz_volume_set_slice_axis(slice, DVZ_VOLUME_AXIS_Z) == 0);
    AT(dvz_volume_set_slice_position(slice, 0.90) == 0);
    AT(dvz_volume_set_opacity(slice, 0.55f) == 0);
    AT(dvz_visual_set_alpha_mode(slice, DVZ_ALPHA_BLENDED) == 0);
    AT(dvz_visual_set_volume_occluded(slice, true) == 0);
    AT(dvz_visual_set_scene_occluded(slice, false) == 0);
    AT(dvz_visual_set_data(mesh, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(mesh, "normal", normals, 4) == 0);
    AT(dvz_visual_set_data(mesh, "color", colors, 4) == 0);
    AT(dvz_visual_set_buffer(mesh, "index", index_buffer) == DVZ_OK);
    AT(dvz_visual_set_depth_test(mesh, true) == 0);
    AT(dvz_visual_set_scene_occluder(mesh, false) == 0);
    dvz_visual_set_visible(mesh, false);

    AT(dvz_panel_add_visual(
           panel, volume,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = 0}) ==
       0);
    AT(dvz_panel_add_visual(
           panel, slice,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = 1}) ==
       0);
    AT(dvz_panel_add_visual(
           panel, mesh,
           &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = 2}) ==
       0);
    AT(dvz_panel_set_volume_occluder(
           panel, volume,
           &(DvzVolumeOcclusionDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzVolumeOcclusionDesc),
               .enabled = true,
               .alpha_threshold = 0.005f,
               .fade_distance = 0.02f,
               .occluded_alpha = 0.05f,
           }) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_volume_slice_mesh_scene_occlusion_toggle skipped: GPU context "
            "failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    if (win == NULL)
    {
        log_warn("test_app_offscreen_volume_slice_mesh_scene_occlusion_toggle skipped: view "
                 "failed");
        tst_skip(suite, "view creation failed");
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
        return 0;
    }

    tst_log_capture_begin(suite);
    int rc = dvz_view_render_once(win);
    AppLogCapture first = {0};
    _app_log_capture_from_suite(suite, &first);
    tst_log_capture_end(suite);
    AT(rc == DVZ_CANVAS_FRAME_READY);
    AT(first.error_count == 0);

    dvz_visual_set_visible(mesh, true);
    AT(dvz_visual_set_scene_occluder(mesh, true) == 0);
    AT(dvz_visual_set_scene_occluded(slice, true) == 0);
    AT(dvz_panel_set_scene_occlusion(
           panel, &(DvzSceneOcclusionDesc){
                      DVZ_STRUCT_INIT_FIELDS(DvzSceneOcclusionDesc),
                      .enabled = true,
                      .depth_bias = 0.0005f,
                      .soft_edge = 0.02f,
                      .hidden_alpha = 0.05f,
                  }) == 0);

    tst_log_capture_begin(suite);
    rc = dvz_view_render_once(win);
    AppLogCapture second = {0};
    _app_log_capture_from_suite(suite, &second);
    tst_log_capture_end(suite);
    AT(rc == DVZ_CANVAS_FRAME_READY);
    AT(!second.sampled_bind_group_miss);
    AT(!second.contract_validation_failed);
    AT(second.error_count == 0);

    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure alpha-blended volume rays stop behind an opaque primitive depth buffer.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_app_offscreen_volume_depth_occluded_by_primitive(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzVisual* occluder = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(occluder);
    ANN(volume);

    vec3 quad[6] = {
        {-0.65f, -0.65f, 0.1f}, {-0.65f, 0.65f, 0.1f}, {0.65f, -0.65f, 0.1f},
        {0.65f, -0.65f, 0.1f},  {-0.65f, 0.65f, 0.1f}, {0.65f, 0.65f, 0.1f},
    };
    DvzColor black[6];
    for (uint32_t i = 0; i < 6; i++)
    {
        black[i] = dvz_color_rgb(0, 0, 0);
    }
    AT(dvz_visual_set_data(occluder, "position", quad, 6) == 0);
    AT(dvz_visual_set_data(occluder, "color", black, 6) == 0);
    AT(dvz_panel_add_visual(panel, occluder, NULL) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 4,
               });
    ANN(field);
    const uint8_t voxels[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255,
    };
    AT(dvz_sampled_field_set_data(
           field, &(DvzFieldDataView){
                      DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2,
                      .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_MIP) == 0);
    AT(dvz_volume_set_step_count(volume, 16) == 0);
    AT(dvz_visual_set_alpha_mode(volume, DVZ_ALPHA_BLENDED) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0.0f, 0.0f, 0.0f, 1.0f));

    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        log_warn(
            "test_app_offscreen_volume_depth_occluded_by_primitive skipped: GPU context failed");
        tst_skip(suite, "GPU context failed");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* win = dvz_view_offscreen(app, figure, 64, 64);
    ANN(win);
    DvzCanvas* canvas = dvz_view_canvas(win);
    ANN(canvas);

    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        dvz_app_run(app, 1);
        if (rgba != NULL)
            dvz_free(rgba);
        rgba = NULL;
        AT(dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) == 0);
        ANN(rgba);
    }
    AT(width == 64);
    AT(height == 64);

    const uint8_t* center = _pixel_at(rgba, width, height, width / 2, height / 2);
    const uint8_t* corner = _pixel_at(rgba, width, height, width / 8, height / 8);
    AT(center[0] < 40 && center[1] < 40 && center[2] < 40);
    AT(corner[0] > 120 || corner[1] > 120 || corner[2] > 120);

    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Prove masked sampled-plane holes, cutoff equality, and retained alpha updates affect depth.
 *
 * @param suite the active test context
 * @param item the active test case
 * @return 0 on success
 */
int test_app_offscreen_sampled_plane_mask_depth(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    const uint8_t pixels[16] = {
        255, 0, 0, 0, 255, 0, 0, 64, 255, 0, 0, 128, 255, 0, 0, 255,
    };
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);
    DvzVisual* plane = _test_sampled_plane(scene, pixels, -0.4f, DVZ_ALPHA_MASK);
    ANN(plane);
    AT(dvz_panel_add_visual(panel, plane, NULL) == DVZ_OK);
    // Draw the background second to prove surviving plane fragments wrote depth.
    DvzVisual* background = _app_primitive_add_quad(
        scene, panel, -0.9f, 0.9f, -0.9f, 0.9f, 0.4f,
        (DvzColor){0, 0, 255, 255}, DVZ_ALPHA_OPAQUE, true);
    ANN(background);
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        tst_skip(suite, "app offscreen capture unavailable");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 128, 64);
    ANN(view);
    DvzCanvas* canvas = dvz_view_canvas(view);
    ANN(canvas);
    const float cutoffs[] = {128.0f / 255.0f, 0.0f, 1.0f, 0.5f, 0.0f, 0.12f};
    const float opacities[] = {1, 1, 1, 0.5f, 1, 0.5f};
    const float base_alphas[] = {1, 1, 1, 1, 0, 0.5f};
    const uint8_t vertex_alphas[] = {255, 255, 255, 255, 255, 128};
    const bool expected[6][4] = {
        {false, false, true, true}, {false, true, true, true},
        {false, false, false, true}, {false, false, false, true},
        {false, false, false, false}, {false, false, false, true},
    };
    const uint32_t xs[4] = {24, 48, 80, 104};
    for (uint32_t c = 0; c < DVZ_ARRAY_COUNT(cutoffs); c++)
    {
        AT(dvz_visual_set_alpha_cutoff(plane, cutoffs[c]) == DVZ_OK);
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        material.alpha_mode = DVZ_ALPHA_MASK;
        material.opacity = opacities[c];
        material.base_color_factor[3] = base_alphas[c];
        AT(dvz_visual_set_material(plane, &material) == DVZ_OK);
        DvzColor colors[4] = {0};
        for (uint32_t v = 0; v < 4; v++)
            colors[v] = (DvzColor){255, 255, 255, vertex_alphas[c]};
        AT(dvz_visual_set_data(plane, "color", colors, 4) == DVZ_OK);
        dvz_app_run(app, 2);
        uint32_t width = 0, height = 0;
        uint8_t* rgba = NULL;
        AT(_app_ao_capture(canvas, &width, &height, &rgba));
        AT(width == 128 && height == 64);
        for (uint32_t x = 0; x < 4; x++)
        {
            const uint8_t* pixel = _pixel_at(rgba, width, height, xs[x], 32);
            AT(pixel[expected[c][x] ? 0 : 2] > 200);
            AT(pixel[expected[c][x] ? 2 : 0] < 30);
        }
        dvz_free(rgba);
    }
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}




/*************************************************************************************************/
/*  RC4 scientific 3D shared harness                                                             */
/*************************************************************************************************/

void _test_scientific_add_gpu_case(
    TstSuite* suite, const char* name, TstFunction test, const char* tags)
{
    ANN(suite);
    ANN(name);
    ANN(test);
    TstCaseDesc desc = tst_case_desc(name, name, test);
    desc.tags = tags;
    desc.resources = TST_SCENE_APP_GPU_RES;
    desc.isolation = TST_ISOLATION_SERIAL;
    desc.fixture = TST_SCENE_APP_GPU_FIXTURE;
    desc.fixture_scope = TST_FIXTURE_SCOPE_PROCESS;
    desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
    desc.setup = _app_gpu_validation_setup;
    desc.teardown = _app_gpu_validation_teardown;
    tst_suite_add_case(suite, desc);
}



DvzApp* _test_scientific_app(TstContext* suite, DvzScene* scene)
{
    ANN(suite);
    ANN(scene);
    if (!_scene_vklite_runtime_available())
    {
        tst_skip(suite, "Vulkan instance creation failed");
        return NULL;
    }
    return _app_test_create(suite, scene);
}



/**
 * Check whether the app fixture can exercise per-sample shading.
 *
 * @param suite the active test context
 * @return true when the device feature is enabled
 */
bool _test_scientific_sample_shading(TstContext* suite)
{
    DvzGpuCtx* ctx = _test_scientific_resources(suite).gpu_ctx;
    if (ctx != NULL && dvz_device_features10(dvz_gpu_ctx_device(ctx))->sampleRateShading)
        return true;
    tst_skip(suite, "sampleRateShading unsupported");
    return false;
}



/**
 * Borrow the active shared fixture's GPU resources for lifecycle assertions.
 *
 * @param suite the active test context
 * @return borrowed resources, or empty resources when no fixture is available
 */
DvzAppResources _test_scientific_resources(TstContext* suite)
{
    DvzAppResources resources = dvz_app_resources();
    DvzTestGpuFixture* fixture =
        (DvzTestGpuFixture*)tst_context_fixture(suite, TST_SCENE_APP_GPU_FIXTURE);
    if (fixture != NULL && fixture->available)
    {
        resources.gpu_ctx = fixture->gpu_ctx;
        resources.runtime = fixture->runtime;
        resources.window_host = fixture->window_host;
    }
    return resources;
}



/**
 * Capture sampled and ordinary WBOIT layers behind a narrow opaque occluder.
 *
 * @param suite the active test context
 * @param reverse whether the transparent layers are attached in reverse order
 * @param zero_alpha whether the sampled layer has zero material opacity
 * @param hidden whether the sampled layer is hidden
 * @return captured pixels, or an unavailable-capture marker
 */
static AppRgbaCapture _app_sampled_plane_wboit_capture(
    TstContext* suite, bool reverse, bool zero_alpha, bool hidden)
{
    AppRgbaCapture out = {0};
    const uint8_t pixels[16] = {
        255, 0, 0, 0, 255, 0, 0, 64, 0, 255, 0, 128, 0, 255, 0, 255,
    };
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return out;
    DvzFigure* figure = dvz_figure(scene, 128, 64, 0);
    DvzPanel* panel = figure != NULL ? dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1}) : NULL;
    if (panel != NULL)
        dvz_panel_set_background_color(panel, dvz_color_from_unit(0, 0, 0, 1));
    DvzVisual* plane = panel != NULL ? _test_sampled_plane(scene, pixels, -0.2f, DVZ_ALPHA_WBOIT) : NULL;
    if (plane == NULL)
        goto cleanup;
    if (zero_alpha)
    {
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        material.alpha_mode = DVZ_ALPHA_WBOIT;
        material.opacity = 0;
        if (dvz_visual_set_material(plane, &material) != DVZ_OK)
            goto cleanup;
    }
    if (dvz_visual_set_visible(plane, !hidden) != DVZ_OK)
        goto cleanup;
    if (!reverse && dvz_panel_add_visual(panel, plane, NULL) != DVZ_OK)
        goto cleanup;
    DvzVisual* blue = _app_primitive_add_quad(
        scene, panel, -0.9f, 0.9f, -0.9f, 0.9f, 0.2f,
        (DvzColor){0, 0, 255, 128}, DVZ_ALPHA_WBOIT, true);
    if (blue == NULL || (reverse && dvz_panel_add_visual(panel, plane, NULL) != DVZ_OK))
        goto cleanup;
    DvzVisual* occluder = _app_primitive_add_quad(
        scene, panel, -0.06f, 0.06f, -0.9f, 0.9f, -0.6f,
        (DvzColor){255, 255, 255, 255}, DVZ_ALPHA_OPAQUE, true);
    if (occluder == NULL)
        goto cleanup;
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        out.skipped = true;
        out.skip_reason = "app offscreen capture unavailable";
        goto cleanup;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 128, 64);
    if (view != NULL)
    {
        // Explicit redraws exercise retained depth reuse, including read-only WBOIT stores.
        for (uint32_t frame = 0; frame < 3; frame++)
        {
            if (dvz_view_request_frame(view) != DVZ_OK ||
                dvz_view_render_once(view) != DVZ_CANVAS_FRAME_READY)
            {
                dvz_app_destroy(app);
                goto cleanup;
            }
        }
        _app_ao_capture(dvz_view_canvas(view), &out.width, &out.height, &out.rgba);
    }
    dvz_app_destroy(app);
cleanup:
    dvz_scene_destroy(scene);
    return out;
}



TstScientificCapture _test_scientific_capture(
    TstContext* suite, DvzScene* scene, DvzFigure* figure, uint32_t width, uint32_t height,
    uint32_t frames)
{
    ANN(suite);
    ANN(scene);
    ANN(figure);
    TstScientificCapture capture = {0};
    DvzApp* app = _test_scientific_app(suite, scene);
    if (app == NULL)
    {
        capture.skipped = true;
        return capture;
    }
    DvzView* view = dvz_view_offscreen(app, figure, width, height);
    if (view == NULL)
    {
        dvz_app_destroy(app);
        return capture;
    }
    dvz_app_run(app, frames > 0 ? frames : 1);
    DvzCanvas* canvas = dvz_view_canvas(view);
    if (canvas == NULL || dvz_canvas_capture_rgba(
                              canvas, &capture.width, &capture.height, &capture.rgba) != DVZ_OK)
    {
        dvz_free(capture.rgba);
        capture.rgba = NULL;
    }
    dvz_app_destroy(app);
    return capture;
}



/**
 * Prove sampled WBOIT evaluation, order independence, zero alpha, and opaque occlusion.
 *
 * @param suite the active test context
 * @param item the active test case
 * @return 0 on success
 */
int test_app_offscreen_sampled_plane_wboit(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    AppRgbaCapture forward = _app_sampled_plane_wboit_capture(suite, false, false, false);
    if (forward.skipped)
    {
        tst_skip(suite, forward.skip_reason);
        return 0;
    }
    ANN(forward.rgba);
    AppRgbaCapture reverse = _app_sampled_plane_wboit_capture(suite, true, false, false);
    ANN(reverse.rgba);
    AT(forward.width == reverse.width && forward.height == reverse.height);
    uint32_t max_delta = 0;
    for (uint32_t i = 0; i < 4 * forward.width * forward.height; i++)
    {
        uint32_t delta = (uint32_t)abs((int)forward.rgba[i] - (int)reverse.rgba[i]);
        max_delta = delta > max_delta ? delta : max_delta;
    }
    AT(max_delta <= 2);
    const uint8_t* hole = _pixel_at(forward.rgba, forward.width, forward.height, 24, 32);
    const uint8_t* red = _pixel_at(forward.rgba, forward.width, forward.height, 48, 32);
    const uint8_t* green = _pixel_at(forward.rgba, forward.width, forward.height, 80, 32);
    const uint8_t* opaque = _pixel_at(forward.rgba, forward.width, forward.height, 64, 32);
    AT(hole[0] < 20 && hole[1] < 20 && hole[2] > 80);
    AT(red[0] > 40 && red[1] < 20 && red[2] > 80);
    AT(green[0] < 20 && green[1] > 80 && green[2] > 80);
    AT(opaque[0] > 240 && opaque[1] > 240 && opaque[2] > 240);
    AppRgbaCapture zero = _app_sampled_plane_wboit_capture(suite, false, true, false);
    AppRgbaCapture hidden = _app_sampled_plane_wboit_capture(suite, false, false, true);
    ANN(zero.rgba);
    ANN(hidden.rgba);
    AT(zero.width == hidden.width && zero.height == hidden.height);
    AT(memcmp(zero.rgba, hidden.rgba, 4 * zero.width * zero.height) == 0);
    dvz_free(forward.rgba);
    dvz_free(reverse.rgba);
    dvz_free(zero.rgba);
    dvz_free(hidden.rgba);
    return 0;
}


/**
 * Preserve ordinary textured-mesh material and cue evaluation through WBOIT.
 *
 * @param suite the active test context
 * @param item the active test case
 * @return 0 on success
 */
int test_app_offscreen_sampled_plane_material(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);
    const uint8_t pixels[16] = {
        128, 64, 32, 255, 64, 128, 32, 255, 32, 64, 128, 255, 128, 128, 64, 255,
    };
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);
    dvz_panel_set_background_color(panel, dvz_color_from_unit(0, 0, 0, 1));
    DvzVisual* plane = _test_sampled_plane(scene, pixels, 0.4f, DVZ_ALPHA_OPAQUE);
    ANN(plane);
    AT(dvz_panel_add_visual(panel, plane, NULL) == DVZ_OK);
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        tst_skip(suite, "app offscreen capture unavailable");
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, 128, 64);
    ANN(view);
    DvzCanvas* canvas = dvz_view_canvas(view);
    ANN(canvas);
    uint8_t uncued_center[4] = {0};
    for (uint32_t c = 0; c < 3; c++)
    {
        DvzMaterialDesc material = dvz_phong_material_desc();
        material.model = c == 0 ? DVZ_MATERIAL_MODEL_UNLIT : DVZ_MATERIAL_MODEL_PHONG;
        material.base_color_factor[0] = 0.7f;
        material.base_color_factor[1] = 0.8f;
        material.base_color_factor[2] = 0.9f;
        AT(dvz_visual_set_material(plane, &material) == DVZ_OK);
        DvzDepthCueDesc cue = dvz_depth_cue_desc();
        cue.mode = DVZ_DEPTH_CUE_FADE_TO_BACKGROUND;
        cue.far_depth = 0.4f;
        cue.strength = 0.75f;
        cue.background_color[0] = cue.background_color[1] = cue.background_color[2] = 0.0f;
        AT(dvz_visual_set_depth_cue(plane, c == 2 ? &cue : NULL) == DVZ_OK);
        dvz_app_run(app, 2);
        uint32_t width = 0, height = 0;
        uint8_t* ordinary = NULL;
        uint8_t* transparent = NULL;
        AT(_app_ao_capture(canvas, &width, &height, &ordinary));
        AT(dvz_visual_set_alpha_mode(plane, DVZ_ALPHA_WBOIT) == DVZ_OK);
        dvz_app_run(app, 2);
        uint32_t oit_width = 0, oit_height = 0;
        AT(_app_ao_capture(canvas, &oit_width, &oit_height, &transparent));
        AT(width == oit_width && height == oit_height);
        const uint8_t* center = _pixel_at(ordinary, width, height, 80, 32);
        AT(center[0] > 10 || center[1] > 10 || center[2] > 10);
        if (c == 1)
            memcpy(uncued_center, center, sizeof(uncued_center));
        if (c == 2)
        {
            // A positive cue contrast prevents ordinary/OIT equality from hiding a dropped cue.
            int uncued_rgb = uncued_center[0] + uncued_center[1] + uncued_center[2];
            int cued_rgb = center[0] + center[1] + center[2];
            AT(cued_rgb + 20 < uncued_rgb);
            AT(center[3] == uncued_center[3]);
        }
        uint32_t max_delta = 0;
        for (uint32_t i = 0; i < 4 * width * height; i++)
        {
            uint32_t delta = (uint32_t)abs((int)ordinary[i] - (int)transparent[i]);
            max_delta = delta > max_delta ? delta : max_delta;
        }
        AT(max_delta <= 2);
        dvz_free(ordinary);
        dvz_free(transparent);
        if (c == 2)
        {
            AT(dvz_visual_set_depth_cue(plane, NULL) == DVZ_OK);
            dvz_app_run(app, 2);
            uint8_t* restored = NULL;
            AT(_app_ao_capture(canvas, &width, &height, &restored));
            center = _pixel_at(restored, width, height, 80, 32);
            for (uint32_t channel = 0; channel < 4; channel++)
                AT(abs((int)center[channel] - (int)uncued_center[channel]) <= 2);
            dvz_free(restored);
        }
    }
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



void _test_scientific_capture_release(TstScientificCapture* capture)
{
    ANN(capture);
    dvz_free(capture->rgba);
    capture->rgba = NULL;
}



const uint8_t* _test_scientific_pixel(const TstScientificCapture* capture, uint32_t x, uint32_t y)
{
    ANN(capture);
    ANN(capture->rgba);
    return _pixel_at(capture->rgba, capture->width, capture->height, x, y);
}

/*************************************************************************************************/
/*  Transparent output                                                                           */
/*************************************************************************************************/

typedef struct
{
    uint32_t width;
    uint32_t height;
    uint8_t* rgba;
} TransparentCapture;



/**
 * Decode one sRGB channel to linear light.
 *
 * @param value encoded channel in [0, 1]
 * @return linear channel
 */
static double _transparent_srgb_decode(double value)
{
    value = value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
    return value <= 0.04045 ? value / 12.92 : pow((value + 0.055) / 1.055, 2.4);
}



/**
 * Encode one linear channel to sRGB.
 *
 * @param value linear channel
 * @return encoded channel in [0, 1]
 */
static double _transparent_srgb_encode(double value)
{
    value = value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
    return value <= 0.0031308 ? 12.92 * value : 1.055 * pow(value, 1.0 / 2.4) - 0.055;
}



/**
 * Render one offscreen frame, optionally resize and render again, then capture it.
 *
 * @param suite active test context
 * @param scene scene to render
 * @param figure figure to render
 * @param view_flags DvzViewDesc flags
 * @param width initial framebuffer width
 * @param height initial framebuffer height
 * @param resize_width framebuffer width after resize, or 0 for no resize
 * @param resize_height framebuffer height after resize
 * @param out owned capture of the last rendered frame
 * @return 0 on success, 1 when the GPU fixture is unavailable, -1 on failure
 */
static int _transparent_capture(
    TstContext* suite, DvzScene* scene, DvzFigure* figure, uint32_t view_flags, uint32_t width,
    uint32_t height, uint32_t resize_width, uint32_t resize_height, TransparentCapture* out)
{
    ANN(out);
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
        return 1;
    DvzViewDesc desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
    DvzViewSizeDesc size = dvz_view_size_desc_framebuffer_px(width, height);
    desc.size_policy = size.policy;
    desc.size_width = size.width;
    desc.size_height = size.height;
    desc.size_strict_framebuffer_size = size.strict_framebuffer_size;
    desc.flags = view_flags;
    DvzView* view = dvz_view(app, figure, &desc);
    bool ok = view != NULL;
    if (ok)
        dvz_app_run(app, 1);
    if (ok && resize_width > 0)
    {
        ok = dvz_view_resize(view, resize_width, resize_height) == DVZ_OK;
        if (ok)
        {
            dvz_view_request_frame(view);
            ok = dvz_view_render_once(view) >= 0;
        }
    }
    ok = ok &&
         dvz_canvas_capture_rgba(dvz_view_canvas(view), &out->width, &out->height, &out->rgba) ==
             DVZ_OK &&
         out->rgba != NULL;
    dvz_app_destroy(app);
    return ok ? 0 : -1;
}



/**
 * Return whether every alpha-zero pixel also has zero RGB.
 *
 * @param capture captured straight RGBA
 * @return whether RGB is zero wherever alpha is zero
 */
static bool _transparent_zero_alpha_has_zero_rgb(const TransparentCapture* capture)
{
    ANN(capture);
    for (uint64_t i = 0; i < (uint64_t)capture->width * capture->height; i++)
    {
        const uint8_t* px = &capture->rgba[4 * i];
        if (px[3] == 0 && (px[0] != 0 || px[1] != 0 || px[2] != 0))
            return false;
    }
    return true;
}



/**
 * Add one point visual at the panel center.
 *
 * @param scene scene owning the visual
 * @param panel destination panel
 * @param color authored color
 * @param diameter point diameter in pixels
 * @param mode alpha mode
 * @return whether the visual was added
 */
static bool _transparent_add_point(
    DvzScene* scene, DvzPanel* panel, DvzColor color, float diameter, DvzAlphaMode mode)
{
    DvzVisual* visual = dvz_point(scene, 0);
    vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
    return visual != NULL && dvz_visual_set_data(visual, "position", position, 1) == 0 &&
           dvz_visual_set_data(visual, "color", &color, 1) == 0 &&
           dvz_visual_set_data(visual, "size", &diameter, 1) == 0 &&
           dvz_visual_set_alpha_mode(visual, mode) == DVZ_OK &&
           dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK &&
           dvz_panel_add_visual(panel, visual, NULL) == 0;
}



/**
 * Transparent output is an offscreen construction choice and refuses GUI overlays.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_view_policy(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 32, 32, 0);
    AT(figure != NULL);
    AT(dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f}) != NULL);
    DvzApp* app = _app_test_create(suite, scene);
    if (app == NULL)
    {
        dvz_scene_destroy(scene);
        return 0;
    }

    DvzViewDesc window = dvz_view_desc(DVZ_VIEW_WINDOW);
    window.flags = DVZ_VIEW_FLAGS_TRANSPARENT;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_view(app, figure, &window) == NULL);
    DvzViewDesc unknown = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
    unknown.flags = 1u << 9;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_view(app, figure, &unknown) == NULL);

    DvzViewDesc desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
    desc.flags = DVZ_VIEW_FLAGS_TRANSPARENT;
    DvzView* view = dvz_view(app, figure, &desc);
    AT(view != NULL);
    // The rejected overlay must leave the view rendering exactly as before.
    AT_EXPECTED_ERROR_STRICT(suite, dvz_view_gui(view, NULL) == NULL);
    dvz_app_run(app, 1);
    uint32_t width = 0, height = 0;
    uint8_t* rgba = NULL;
    AT(dvz_canvas_capture_rgba(dvz_view_canvas(view), &width, &height, &rgba) == DVZ_OK);
    AT(rgba != NULL && width > 0 && height > 0);
    for (uint64_t i = 0; i < 4ull * width * height; i++)
        AT(rgba[i] == 0);
    dvz_free(rgba);
    dvz_app_destroy(app);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Empty panels, margins and freshly resized targets are transparent black.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_empty_margins_resize(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    for (uint32_t resize = 0; resize < 2; resize++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = dvz_figure(scene, 64, 48, 0);
        AT(figure != NULL);
        AT(dvz_panel(figure, &(DvzPanelDesc){0.25f, 0.25f, 0.5f, 0.5f}) != NULL);
        TransparentCapture capture = {0};
        int rc = _transparent_capture(
            suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 48, resize ? 80 : 0,
            resize ? 60 : 0, &capture);
        if (rc == 1)
        {
            dvz_scene_destroy(scene);
            return 0;
        }
        AT(rc == 0);
        AT(capture.width == (resize ? 80u : 64u));
        AT(capture.height == (resize ? 60u : 48u));
        for (uint64_t i = 0; i < 4ull * capture.width * capture.height; i++)
            AT(capture.rgba[i] == 0);
        dvz_free(capture.rgba);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * An opaque disc keeps its straight color across the analytic rim in both color pipelines.
 *
 * Association errors show up as darkened or brightened rim RGB, whatever the coverage is.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_disc_rim_is_straight(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const DvzColorPipeline pipelines[2] = {
        DVZ_COLOR_PIPELINE_LINEAR_SRGB, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND};
    for (uint32_t p = 0; p < 2; p++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        AT(figure != NULL);
        AT(dvz_figure_set_color_pipeline(figure, pipelines[p]) == DVZ_OK);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        AT(panel != NULL);
        AT(_transparent_add_point(
            scene, panel, (DvzColor){255, 0, 0, 255}, 28.0f, DVZ_ALPHA_OPAQUE));
        TransparentCapture capture = {0};
        int rc = _transparent_capture(
            suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 64, 0, 0, &capture);
        if (rc == 1)
        {
            dvz_scene_destroy(scene);
            return 0;
        }
        AT(rc == 0);
        const uint8_t* center = _pixel_at(capture.rgba, capture.width, capture.height, 32, 32);
        AT(center[0] >= 254 && center[1] <= 1 && center[2] <= 1 && center[3] >= 254);
        AT(_pixel_at(capture.rgba, capture.width, capture.height, 1, 1)[3] == 0);
        AT(_transparent_zero_alpha_has_zero_rgb(&capture));
        uint32_t rim = 0;
        for (uint64_t i = 0; i < (uint64_t)capture.width * capture.height; i++)
        {
            const uint8_t* px = &capture.rgba[4 * i];
            if (px[3] == 0 || px[3] == 255)
                continue;
            AT(px[0] >= 250 && px[1] <= 3 && px[2] <= 3);
            rim++;
        }
        AT(rim >= 8);
        dvz_free(capture.rgba);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Check red coverage over a partial-alpha blue clear using joint RGBA rounding intervals.
 *
 * Straight linear channels obey R + B = 1 and A - ab - A * R * (1 - ab) = 0. Infer neither
 * coverage nor an exact color from rounded A8: near the clear alpha, half an alpha byte can
 * change encoded red by more than four bytes. RGB intervals include one byte for UNORM8 and
 * encoding arithmetic. Every associated working channel lies in [0, 1], where binary16
 * rounding is at most 2^-12. The sum permits three such errors divided by alpha; the second
 * equation permits one alpha and one red error. The clear alpha has its own binary16 interval.
 *
 * @param px captured straight-sRGB RGBA8 pixel
 * @param background_alpha specified blue clear alpha
 * @return whether the pixel satisfies the independent source-over equations
 */
static bool _transparent_disc_background_pixel_valid(const uint8_t* px, double background_alpha)
{
    const double half_ulp16 = 1.0 / 4096.0;
    const double a0 = fmax(0.0, ((double)px[3] - 0.5) / 255.0);
    const double a1 = fmin(1.0, ((double)px[3] + 0.5) / 255.0);
    const double r0 = _transparent_srgb_decode(fmax(0.0, ((double)px[0] - 1.0) / 255.0));
    const double r1 = _transparent_srgb_decode(fmin(1.0, ((double)px[0] + 1.0) / 255.0));
    const double b0 = _transparent_srgb_decode(fmax(0.0, ((double)px[2] - 1.0) / 255.0));
    const double b1 = _transparent_srgb_decode(fmin(1.0, ((double)px[2] + 1.0) / 255.0));
    const double ab0 = background_alpha - half_ulp16;
    const double ab1 = background_alpha + half_ulp16;
    const double sum_error = 3.0 * half_ulp16 / fmax(a0, background_alpha) + 1e-6;
    if (r0 + b0 > 1.0 + sum_error || r1 + b1 < 1.0 - sum_error || px[1] > 2)
        return false;
    const double lo = a0 * (1.0 - r1 + r1 * ab1) - ab1;
    const double hi = a1 * (1.0 - r0 + r0 * ab0) - ab0;
    const double blend_error = 2.0 * half_ulp16 + 1e-6;
    return lo <= blend_error && hi >= -blend_error;
}



/**
 * A partial-alpha background composites behind an opaque disc, including its rim.
 *
 * Joint RGBA intervals follow independent source-over equations and format quantization.
 * An association-error control ensures that the oracle still rejects a darkened export.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_background_behind_disc(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 255, 128)) == DVZ_OK);
    AT(_transparent_add_point(scene, panel, (DvzColor){255, 0, 0, 255}, 28.0f, DVZ_ALPHA_OPAQUE));
    TransparentCapture capture = {0};
    int rc = _transparent_capture(
        suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 64, 0, 0, &capture);
    if (rc == 1)
    {
        dvz_scene_destroy(scene);
        return 0;
    }
    AT(rc == 0);

    const uint8_t* corner = _pixel_at(capture.rgba, capture.width, capture.height, 2, 2);
    AT(corner[0] <= 1 && corner[1] <= 1 && corner[2] >= 254);
    AT(abs((int)corner[3] - 128) <= 1);
    const uint8_t* center = _pixel_at(capture.rgba, capture.width, capture.height, 32, 32);
    AT(center[0] >= 254 && center[1] <= 1 && center[2] <= 1 && center[3] >= 254);

    const double background_alpha = 128.0 / 255.0;
    // Half red coverage over half-alpha blue: straight export versus missing unpremultiplication.
    const uint8_t correct_control[4] = {213, 0, 156, 192};
    const uint8_t associated_control[4] = {188, 0, 137, 192};
    AT(_transparent_disc_background_pixel_valid(correct_control, background_alpha));
    AT(!_transparent_disc_background_pixel_valid(associated_control, background_alpha));
    uint32_t rim = 0;
    for (uint64_t i = 0; i < (uint64_t)capture.width * capture.height; i++)
    {
        const uint8_t* px = &capture.rgba[4 * i];
        if (px[3] <= 130 || px[3] >= 253)
            continue;
        AT(_transparent_disc_background_pixel_valid(px, background_alpha));
        rim++;
    }
    AT(rim >= 8);
    dvz_free(capture.rgba);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Two translucent layers follow ordered source-over in both orders and both pipelines.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_translucent_layers_both_orders(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const DvzColor red = {255, 0, 0, 128};
    const DvzColor blue = {0, 0, 255, 128};
    const double a = 128.0 / 255.0;
    const double alpha = a + a * (1.0 - a);
    for (uint32_t legacy = 0; legacy < 2; legacy++)
    {
        int first_red = -1;
        for (uint32_t order = 0; order < 2; order++)
        {
            DvzScene* scene = dvz_scene();
            AT(scene != NULL);
            DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
            AT(figure != NULL);
            AT(dvz_figure_set_color_pipeline(
                   figure, legacy ? DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND
                                  : DVZ_COLOR_PIPELINE_LINEAR_SRGB) == DVZ_OK);
            DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
            AT(panel != NULL);
            const DvzColor bottom = order == 0 ? red : blue;
            const DvzColor top = order == 0 ? blue : red;
            AT(_transparent_add_point(scene, panel, bottom, 40.0f, DVZ_ALPHA_BLENDED));
            AT(_transparent_add_point(scene, panel, top, 40.0f, DVZ_ALPHA_BLENDED));
            TransparentCapture capture = {0};
            int rc = _transparent_capture(
                suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 64, 0, 0, &capture);
            if (rc == 1)
            {
                dvz_scene_destroy(scene);
                return 0;
            }
            AT(rc == 0);
            // Straight red share: top contributes a, bottom a (1 - a), over total alpha.
            const double red_share = (order == 0 ? a * (1.0 - a) : a) / alpha;
            const double blue_share = (order == 0 ? a : a * (1.0 - a)) / alpha;
            const double expected_red =
                255.0 * (legacy ? red_share : _transparent_srgb_encode(red_share));
            const double expected_blue =
                255.0 * (legacy ? blue_share : _transparent_srgb_encode(blue_share));
            const uint8_t* center = _pixel_at(capture.rgba, capture.width, capture.height, 32, 32);
            AT(fabs(center[0] - expected_red) <= 2.0);
            AT(fabs(center[2] - expected_blue) <= 2.0);
            AT(center[1] <= 1);
            AT(fabs(center[3] - 255.0 * alpha) <= 1.0);
            AT(_transparent_zero_alpha_has_zero_rgb(&capture));
            if (order == 0)
                first_red = center[0];
            else
                AT(abs(first_red - (int)center[0]) > 20);
            dvz_free(capture.rgba);
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}



/**
 * Transparent output composited over the opaque clear color reproduces the opaque render.
 *
 * The scene has overlapping panels, an opaque background, opaque and translucent content and
 * empty figure margins. Source-over is associative, so this equality holds pixel by pixel.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_matches_opaque_over_clear(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    TransparentCapture captures[2] = {0};
    for (uint32_t transparent = 0; transparent < 2; transparent++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = dvz_figure(scene, 96, 64, 0);
        AT(figure != NULL);
        DvzPanel* back = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.6f, 0.7f});
        DvzPanel* front = dvz_panel(figure, &(DvzPanelDesc){0.45f, 0.35f, 0.5f, 0.6f});
        AT(back != NULL && front != NULL);
        AT(dvz_panel_set_background_color(back, dvz_color_rgba(40, 60, 90, 255)) == DVZ_OK);
        AT(_transparent_add_point(
            scene, back, (DvzColor){255, 0, 0, 255}, 20.0f, DVZ_ALPHA_OPAQUE));
        AT(_transparent_add_point(
            scene, front, (DvzColor){0, 0, 255, 128}, 30.0f, DVZ_ALPHA_BLENDED));
        AT(_transparent_add_point(
            scene, front, (DvzColor){0, 255, 0, 255}, 10.0f, DVZ_ALPHA_OPAQUE));
        int rc = _transparent_capture(
            suite, scene, figure, transparent ? DVZ_VIEW_FLAGS_TRANSPARENT : 0, 96, 64, 0, 0,
            &captures[transparent]);
        dvz_scene_destroy(scene);
        if (rc == 1)
        {
            dvz_free(captures[0].rgba);
            return 0;
        }
        AT(rc == 0);
    }
    AT(captures[0].width == captures[1].width && captures[0].height == captures[1].height);
    AT(_transparent_zero_alpha_has_zero_rgb(&captures[1]));

    // Opaque views clear to this linear color in src/app/app.c.
    const double clear[3] = {0.05, 0.05, 0.08};
    uint32_t mismatches = 0;
    for (uint64_t i = 0; i < (uint64_t)captures[0].width * captures[0].height; i++)
    {
        const uint8_t* opaque = &captures[0].rgba[4 * i];
        const uint8_t* straight = &captures[1].rgba[4 * i];
        const double alpha = straight[3] / 255.0;
        for (uint32_t c = 0; c < 3; c++)
        {
            const double linear =
                _transparent_srgb_decode(straight[c] / 255.0) * alpha + clear[c] * (1.0 - alpha);
            const double expected = 255.0 * _transparent_srgb_encode(linear);
            // Allow one 8-bit step of linear storage in the opaque path.
            const double step = 255.0 *
                                (_transparent_srgb_encode(linear + 1.0 / 255.0) -
                                 _transparent_srgb_encode(linear - 1.0 / 255.0)) /
                                2.0;
            if (fabs(opaque[c] - expected) > 2.0 + step)
                mismatches++;
        }
    }
    AT(mismatches == 0);
    dvz_free(captures[0].rgba);
    dvz_free(captures[1].rgba);
    return 0;
}



/**
 * Render one centered point in a full-figure panel of a transparent 64x64 view.
 *
 * @param suite active test context
 * @param color authored color
 * @param diameter point diameter in pixels
 * @param mode alpha mode
 * @param msaa optional panel MSAA descriptor
 * @param out owned capture
 * @return 0 on success, 1 when the GPU fixture is unavailable, -1 on failure
 */
static int _transparent_render_point(
    TstContext* suite, DvzColor color, float diameter, DvzAlphaMode mode, const DvzMsaaDesc* msaa,
    TransparentCapture* out)
{
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return -1;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel =
        figure != NULL ? dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f}) : NULL;
    bool ok = panel != NULL && (msaa == NULL || dvz_panel_set_msaa(panel, msaa) == DVZ_OK) &&
              _transparent_add_point(scene, panel, color, diameter, mode);
    int rc = ok ? _transparent_capture(
                      suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 64, 0, 0, out)
                : -1;
    dvz_scene_destroy(scene);
    return rc;
}



/**
 * Return whether every partially covered pixel keeps straight pure red.
 *
 * @param capture captured straight RGBA
 * @param out_partial number of pixels with alpha strictly between 0 and 255
 * @return whether all partial pixels are straight red
 */
static bool
_transparent_partial_pixels_are_red(const TransparentCapture* capture, uint32_t* out_partial)
{
    ANN(capture);
    ANN(out_partial);
    *out_partial = 0;
    for (uint64_t i = 0; i < (uint64_t)capture->width * capture->height; i++)
    {
        const uint8_t* px = &capture->rgba[4 * i];
        if (px[3] == 0 || px[3] == 255)
            continue;
        (*out_partial)++;
        if (px[0] < 250 || px[1] > 3 || px[2] > 3)
            return false;
    }
    return true;
}



/**
 * Return whether every pixel of a capture is transparent black.
 *
 * @param capture captured straight RGBA
 * @return whether all bytes are zero
 */
static bool _transparent_capture_is_empty(const TransparentCapture* capture)
{
    ANN(capture);
    for (uint64_t i = 0; i < 4ull * capture->width * capture->height; i++)
        if (capture->rgba[i] != 0)
            return false;
    return true;
}



/**
 * OPAQUE draws write alpha one times coverage, whatever their authored alpha. Zero authored
 * alpha still hides the draw, and BLENDED draws keep their authored alpha.
 *
 * Expectations: a covered OPAQUE pixel has alpha 1; an edge pixel's alpha is its coverage, so
 * it is the same for authored alpha 255 and 128; a BLENDED pixel has its authored alpha.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_opaque_alpha_policy(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    // Analytic points: authored alpha 255, 128 and 1 must give the same alpha everywhere.
    const uint8_t authored[3] = {255, 128, 1};
    TransparentCapture points[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
    {
        int rc = _transparent_render_point(
            suite, (DvzColor){255, 0, 0, authored[i]}, 28.0f, DVZ_ALPHA_OPAQUE, NULL, &points[i]);
        if (rc == 1)
        {
            for (uint32_t j = 0; j < i; j++)
                dvz_free(points[j].rgba);
            return 0;
        }
        AT(rc == 0);
        const uint8_t* center =
            _pixel_at(points[i].rgba, points[i].width, points[i].height, 32, 32);
        AT(center[0] >= 254 && center[1] <= 1 && center[2] <= 1 && center[3] >= 254);
        uint32_t partial = 0;
        AT(_transparent_partial_pixels_are_red(&points[i], &partial));
        AT(partial >= 8);
        AT(_transparent_zero_alpha_has_zero_rgb(&points[i]));
    }
    for (uint32_t i = 1; i < 3; i++)
    {
        AT(points[i].width == points[0].width && points[i].height == points[0].height);
        for (uint64_t p = 0; p < (uint64_t)points[0].width * points[0].height; p++)
            AT(abs((int)points[i].rgba[4 * p + 3] - (int)points[0].rgba[4 * p + 3]) <= 1);
    }
    for (uint32_t i = 0; i < 3; i++)
        dvz_free(points[i].rgba);

    // Zero authored alpha hides an OPAQUE point entirely.
    TransparentCapture hidden = {0};
    AT(_transparent_render_point(
           suite, (DvzColor){255, 0, 0, 0}, 28.0f, DVZ_ALPHA_OPAQUE, NULL, &hidden) == 0);
    AT(_transparent_capture_is_empty(&hidden));
    dvz_free(hidden.rgba);

    // A BLENDED point keeps its authored alpha at full coverage.
    TransparentCapture blended = {0};
    AT(_transparent_render_point(
           suite, (DvzColor){255, 0, 0, 128}, 28.0f, DVZ_ALPHA_BLENDED, NULL, &blended) == 0);
    const uint8_t* center = _pixel_at(blended.rgba, blended.width, blended.height, 32, 32);
    AT(abs((int)center[3] - 128) <= 1);
    AT(center[0] >= 254 && center[1] <= 1 && center[2] <= 1);
    dvz_free(blended.rgba);

    // Non-analytic primitives: authored alpha 128 becomes 1 inside; alpha 0 stays hidden.
    const uint8_t quad_alpha[2] = {128, 0};
    for (uint32_t q = 0; q < 2; q++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        AT(figure != NULL);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        AT(panel != NULL);
        AT(_app_primitive_add_quad(
               scene, panel, -0.5f, 0.5f, -0.5f, 0.5f, 0.0f, (DvzColor){0, 255, 0, quad_alpha[q]},
               DVZ_ALPHA_OPAQUE, false) != NULL);
        TransparentCapture capture = {0};
        AT(_transparent_capture(
               suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 64, 0, 0, &capture) == 0);
        const uint8_t* px = _pixel_at(capture.rgba, capture.width, capture.height, 32, 32);
        if (q == 0)
        {
            AT(px[0] <= 1 && px[1] >= 254 && px[2] <= 1 && px[3] == 255);
        }
        else
        {
            AT(_transparent_capture_is_empty(&capture));
        }
        dvz_free(capture.rgba);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Create a one-triangle unlit textured mesh whose four texels share one RGBA value.
 *
 * The triangle has a diagonal edge, so MSAA produces partial coverage along it.
 *
 * @param scene scene owning the visual and resources
 * @param texel RGBA texel value
 * @param mode alpha mode
 * @return created mesh, or NULL on setup failure
 */
static DvzVisual*
_transparent_textured_triangle(DvzScene* scene, DvzColor texel, DvzAlphaMode mode)
{
    ANN(scene);
    DvzVisual* visual = dvz_mesh(scene, 0);
    if (visual == NULL)
        return NULL;
    vec3 positions[3] = {{-0.9f, -0.9f, 0.0f}, {-0.9f, 0.9f, 0.0f}, {0.9f, -0.9f, 0.0f}};
    vec3 normals[3] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    vec2 uv[3] = {{0, 0}, {0, 1}, {1, 0}};
    DvzColor colors[3] = {{255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}};
    DvzIndex indices[3] = {0, 1, 2};
    uint8_t pixels[16] = {0};
    for (uint32_t i = 0; i < 4; i++)
    {
        pixels[4 * i + 0] = texel.r;
        pixels[4 * i + 1] = texel.g;
        pixels[4 * i + 2] = texel.b;
        pixels[4 * i + 3] = texel.a;
    }
    DvzSceneBufferDesc buffer_desc = dvz_scene_buffer_desc();
    buffer_desc.usage = DVZ_SCENE_BUFFER_USAGE_INDEX;
    buffer_desc.stride = sizeof(DvzIndex);
    DvzSceneBuffer* buffer = dvz_scene_buffer(scene, &buffer_desc);
    DvzSampledFieldDesc field_desc = dvz_sampled_field_desc();
    field_desc.semantic = DVZ_FIELD_SEMANTIC_COLOR;
    field_desc.color_role = DVZ_COLOR_ROLE_LINEAR_COLOR;
    field_desc.width = 4;
    field_desc.height = 1;
    DvzSampledField* field = dvz_sampled_field(scene, &field_desc);
    if (buffer == NULL || field == NULL)
        return NULL;
    DvzFieldDataView view = dvz_field_data_view();
    view.data = pixels;
    view.bytes_per_row = 16;
    view.rows_per_image = 1;
    DvzFieldSamplingDesc sampling = dvz_field_sampling_desc();
    sampling.min_filter = DVZ_FIELD_FILTER_NEAREST;
    sampling.mag_filter = DVZ_FIELD_FILTER_NEAREST;
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    material.alpha_mode = mode;
    if (dvz_scene_buffer_set_data(buffer, indices, sizeof(indices)) != DVZ_OK ||
        dvz_sampled_field_set_data(field, &view) != DVZ_OK ||
        dvz_visual_set_data(visual, "position", positions, 3) != DVZ_OK ||
        dvz_visual_set_data(visual, "color", colors, 3) != DVZ_OK ||
        dvz_visual_set_data(visual, "normal", normals, 3) != DVZ_OK ||
        dvz_visual_set_data(visual, "texcoords", uv, 3) != DVZ_OK ||
        dvz_visual_set_buffer(visual, "index", buffer) != DVZ_OK ||
        dvz_visual_set_field(visual, "texture", field) != DVZ_OK ||
        dvz_visual_set_field_sampling(visual, "texture", &sampling) != DVZ_OK ||
        dvz_visual_set_material(visual, &material) != DVZ_OK)
        return NULL;
    return visual;
}



/**
 * MASK and OPAQUE meshes keep alpha one inside, honor the cutoff and zero alpha, and get edge
 * coverage only from MSAA, with straight color on the resolved edge.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_mask_msaa_coverage(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    typedef struct
    {
        DvzAlphaMode mode;
        uint8_t alpha;
        bool visible;
    } MaskCase;
    // MASK uses cutoff 0.5: 128/255 survives, 64/255 does not. OPAQUE hides only alpha 0.
    const MaskCase cases[5] = {
        {DVZ_ALPHA_MASK, 128, true},  {DVZ_ALPHA_MASK, 64, false}, {DVZ_ALPHA_OPAQUE, 64, true},
        {DVZ_ALPHA_OPAQUE, 0, false}, {DVZ_ALPHA_MASK, 0, false},
    };
    for (uint32_t c = 0; c < DVZ_ARRAY_COUNT(cases); c++)
    {
        for (uint32_t msaa_on = 0; msaa_on < 2; msaa_on++)
        {
            DvzScene* scene = dvz_scene();
            AT(scene != NULL);
            DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
            AT(figure != NULL);
            DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
            AT(panel != NULL);
            if (msaa_on)
            {
                DvzMsaaDesc msaa = dvz_msaa_desc();
                msaa.sample_count = 4;
                msaa.alpha_to_coverage = false;
                AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
            }
            DvzVisual* mesh = _transparent_textured_triangle(
                scene, (DvzColor){255, 0, 0, cases[c].alpha}, cases[c].mode);
            AT(mesh != NULL);
            if (cases[c].mode == DVZ_ALPHA_MASK)
                AT(dvz_visual_set_alpha_cutoff(mesh, 0.5f) == DVZ_OK);
            AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
            TransparentCapture capture = {0};
            int rc = _transparent_capture(
                suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 64, 0, 0, &capture);
            if (rc == 1)
            {
                dvz_scene_destroy(scene);
                return 0;
            }
            AT(rc == 0);
            if (!cases[c].visible)
            {
                AT(_transparent_capture_is_empty(&capture));
            }
            else
            {
                uint32_t covered = 0;
                for (uint64_t i = 0; i < (uint64_t)capture.width * capture.height; i++)
                {
                    const uint8_t* px = &capture.rgba[4 * i];
                    if (px[3] == 255)
                    {
                        AT(px[0] >= 254 && px[1] <= 1 && px[2] <= 1);
                        covered++;
                    }
                }
                uint32_t partial = 0;
                AT(_transparent_partial_pixels_are_red(&capture, &partial));
                AT(covered >= 200);
                // Without MSAA a mesh edge is binary; with 4x MSAA the diagonal is partial.
                AT(msaa_on ? partial >= 8 : partial == 0);
                AT(_transparent_zero_alpha_has_zero_rgb(&capture));
            }
            dvz_free(capture.rgba);
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}



/**
 * A supported 4x MSAA panel without alpha-to-coverage keeps a straight analytic point rim.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_msaa_point_rim(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzMsaaDesc msaa = dvz_msaa_desc();
    msaa.sample_count = 4;
    msaa.alpha_to_coverage = false;
    TransparentCapture capture = {0};
    int rc = _transparent_render_point(
        suite, (DvzColor){255, 0, 0, 255}, 28.0f, DVZ_ALPHA_OPAQUE, &msaa, &capture);
    if (rc == 1)
        return 0;
    AT(rc == 0);
    const uint8_t* center = _pixel_at(capture.rgba, capture.width, capture.height, 32, 32);
    AT(center[0] >= 254 && center[1] <= 1 && center[2] <= 1 && center[3] >= 254);
    AT(_pixel_at(capture.rgba, capture.width, capture.height, 1, 1)[3] == 0);
    uint32_t partial = 0;
    AT(_transparent_partial_pixels_are_red(&capture, &partial));
    AT(partial >= 8);
    AT(_transparent_zero_alpha_has_zero_rgb(&capture));
    dvz_free(capture.rgba);
    return 0;
}



/**
 * A partial-alpha panel background stays behind every panel draw, including a lower z layer
 * OPAQUE point and a BLENDED point.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_background_order(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    for (uint32_t blended = 0; blended < 2; blended++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        AT(figure != NULL);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        AT(panel != NULL);
        AT(dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 255, 128)) == DVZ_OK);
        DvzVisual* visual = dvz_point(scene, 0);
        AT(visual != NULL);
        vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
        DvzColor color = {255, 0, 0, blended ? 128 : 255};
        float size = 28.0f;
        AT(dvz_visual_set_data(visual, "position", position, 1) == 0);
        AT(dvz_visual_set_data(visual, "color", &color, 1) == 0);
        AT(dvz_visual_set_data(visual, "size", &size, 1) == 0);
        AT(dvz_visual_set_alpha_mode(visual, blended ? DVZ_ALPHA_BLENDED : DVZ_ALPHA_OPAQUE) ==
           DVZ_OK);
        DvzVisualAttachDesc attach = dvz_visual_attach_desc();
        attach.z_layer = -5;
        AT(dvz_panel_add_visual(panel, visual, &attach) == DVZ_OK);
        TransparentCapture capture = {0};
        int rc = _transparent_capture(
            suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 64, 0, 0, &capture);
        if (rc == 1)
        {
            dvz_scene_destroy(scene);
            return 0;
        }
        AT(rc == 0);
        const uint8_t* corner = _pixel_at(capture.rgba, capture.width, capture.height, 2, 2);
        AT(corner[0] <= 1 && corner[1] <= 1 && corner[2] >= 254);
        AT(abs((int)corner[3] - 128) <= 1);
        const uint8_t* center = _pixel_at(capture.rgba, capture.width, capture.height, 32, 32);
        if (!blended)
        {
            AT(center[0] >= 254 && center[1] <= 1 && center[2] <= 1 && center[3] >= 254);
        }
        else
        {
            // Red a over blue a: A = a + a (1 - a); straight shares a / A and a (1 - a) / A.
            const double a = 128.0 / 255.0;
            const double alpha = a + a * (1.0 - a);
            AT(fabs(center[0] - 255.0 * _transparent_srgb_encode(a / alpha)) <= 2.0);
            AT(fabs(center[2] - 255.0 * _transparent_srgb_encode(a * (1.0 - a) / alpha)) <= 2.0);
            AT(center[1] <= 1);
            AT(fabs(center[3] - 255.0 * alpha) <= 1.0);
        }
        dvz_free(capture.rgba);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Tiny authored alpha keeps straight color, and zero authored alpha writes nothing.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_tiny_alpha(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    TransparentCapture tiny = {0};
    int rc = _transparent_render_point(
        suite, (DvzColor){255, 0, 0, 1}, 28.0f, DVZ_ALPHA_BLENDED, NULL, &tiny);
    if (rc == 1)
        return 0;
    AT(rc == 0);
    const uint8_t* center = _pixel_at(tiny.rgba, tiny.width, tiny.height, 32, 32);
    AT(center[3] == 1);
    AT(center[0] >= 253 && center[1] <= 2 && center[2] <= 2);
    // Rim alpha is coverage / 255. Below half a byte it rounds to 0 and the final pass writes
    // transparent black; from half a byte it rounds to 1 and keeps straight red.
    uint32_t kept = 0;
    uint32_t cleared = 0;
    for (uint64_t i = 0; i < (uint64_t)tiny.width * tiny.height; i++)
    {
        const uint8_t* px = &tiny.rgba[4 * i];
        if (px[3] == 0)
        {
            AT(px[0] == 0 && px[1] == 0 && px[2] == 0);
            cleared++;
            continue;
        }
        AT(px[3] == 1);
        AT(px[0] >= 253 && px[1] <= 2 && px[2] <= 2);
        kept++;
    }
    AT(kept >= 1 && cleared >= 1);
    dvz_free(tiny.rgba);

    TransparentCapture zero = {0};
    AT(_transparent_render_point(
           suite, (DvzColor){255, 0, 0, 0}, 28.0f, DVZ_ALPHA_BLENDED, NULL, &zero) == 0);
    AT(_transparent_capture_is_empty(&zero));
    dvz_free(zero.rgba);
    return 0;
}



/**
 * Render one red round-join path with three points into a 64x64 view.
 *
 * Transparent views have no panel background. Ordinary views draw over an opaque black
 * background in the linear pipeline.
 *
 * @param suite active test context
 * @param alpha authored alpha of every point
 * @param mode alpha mode
 * @param transparent whether the view uses transparent output
 * @param out owned capture
 * @return 0 on success, 1 when the GPU fixture is unavailable, -1 on failure
 */
static int _transparent_render_path(
    TstContext* suite, uint8_t alpha, DvzAlphaMode mode, bool transparent, TransparentCapture* out)
{
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return -1;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel =
        figure != NULL ? dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f}) : NULL;
    DvzVisual* visual = dvz_path(scene, 0);
    vec3 points[3] = {{-0.6f, -0.4f, 0.0f}, {0.0f, 0.5f, 0.0f}, {0.6f, -0.4f, 0.0f}};
    DvzColor colors[3] = {{255, 0, 0, alpha}, {255, 0, 0, alpha}, {255, 0, 0, alpha}};
    float widths[3] = {8.0f, 8.0f, 8.0f};
    bool ok = panel != NULL && visual != NULL &&
              (transparent ||
               dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK) &&
              dvz_visual_set_data(visual, "position", points, 3) == DVZ_OK &&
              dvz_visual_set_data(visual, "color", colors, 3) == DVZ_OK &&
              dvz_visual_set_data(visual, "stroke_width_px", widths, 3) == DVZ_OK &&
              dvz_path_set_join(visual, DVZ_PATH_JOIN_ROUND, 4.0f) == DVZ_OK &&
              dvz_visual_set_alpha_mode(visual, mode) == DVZ_OK &&
              dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK;
    int rc = ok ? _transparent_capture(
                      suite, scene, figure, transparent ? DVZ_VIEW_FLAGS_TRANSPARENT : 0, 64, 64,
                      0, 0, out)
                : -1;
    dvz_scene_destroy(scene);
    return rc;
}



/**
 * Path fragments apply the authored-alpha hook: OPAQUE paths write alpha one times coverage in
 * transparent output, while BLENDED paths keep authored alpha in both outputs.
 *
 * Expectations, with c the coverage measured from an OPAQUE alpha-255 path:
 * - transparent OPAQUE alpha 128: alpha byte = c (within 1), straight red on partial pixels;
 * - transparent OPAQUE alpha 0: nothing is written;
 * - transparent BLENDED alpha 128: alpha byte = c * 128 / 255 (within 2), straight red;
 * - ordinary BLENDED alpha 128 over black: linear red = (128 / 255) times the linear red of the
 *   ordinary OPAQUE alpha-255 path (within 0.012), alpha 255.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_path_alpha_policy(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    TransparentCapture full = {0};
    int rc = _transparent_render_path(suite, 255, DVZ_ALPHA_OPAQUE, true, &full);
    if (rc == 1)
        return 0;
    AT(rc == 0);
    TransparentCapture half = {0};
    AT(_transparent_render_path(suite, 128, DVZ_ALPHA_OPAQUE, true, &half) == 0);
    AT(half.width == full.width && half.height == full.height);
    const uint64_t count = (uint64_t)full.width * full.height;
    uint32_t covered = 0;
    for (uint64_t p = 0; p < count; p++)
    {
        AT(abs((int)half.rgba[4 * p + 3] - (int)full.rgba[4 * p + 3]) <= 1);
        if (full.rgba[4 * p + 3] == 255)
            covered++;
    }
    AT(covered >= 32);
    uint32_t partial = 0;
    AT(_transparent_partial_pixels_are_red(&half, &partial));
    AT(partial >= 16);
    AT(_transparent_zero_alpha_has_zero_rgb(&half));
    dvz_free(half.rgba);

    TransparentCapture hidden = {0};
    AT(_transparent_render_path(suite, 0, DVZ_ALPHA_OPAQUE, true, &hidden) == 0);
    AT(_transparent_capture_is_empty(&hidden));
    dvz_free(hidden.rgba);

    TransparentCapture blended = {0};
    AT(_transparent_render_path(suite, 128, DVZ_ALPHA_BLENDED, true, &blended) == 0);
    AT(blended.width == full.width && blended.height == full.height);
    uint32_t mid = 0;
    for (uint64_t p = 0; p < count; p++)
    {
        const double expected = full.rgba[4 * p + 3] * 128.0 / 255.0;
        AT(fabs(blended.rgba[4 * p + 3] - expected) <= 2.0);
        if (full.rgba[4 * p + 3] == 255)
            mid++;
    }
    AT(mid >= 32);
    partial = 0;
    AT(_transparent_partial_pixels_are_red(&blended, &partial));
    AT(partial >= 32);
    AT(_transparent_zero_alpha_has_zero_rgb(&blended));
    dvz_free(blended.rgba);
    dvz_free(full.rgba);

    TransparentCapture ordinary_full = {0};
    TransparentCapture ordinary_half = {0};
    AT(_transparent_render_path(suite, 255, DVZ_ALPHA_OPAQUE, false, &ordinary_full) == 0);
    AT(_transparent_render_path(suite, 128, DVZ_ALPHA_BLENDED, false, &ordinary_half) == 0);
    AT(ordinary_half.width == ordinary_full.width &&
       ordinary_half.height == ordinary_full.height);
    uint32_t inside = 0;
    for (uint64_t p = 0; p < (uint64_t)ordinary_full.width * ordinary_full.height; p++)
    {
        const uint8_t* f = &ordinary_full.rgba[4 * p];
        const uint8_t* h = &ordinary_half.rgba[4 * p];
        AT(f[3] == 255 && h[3] == 255);
        AT(f[1] <= 1 && f[2] <= 1 && h[1] <= 1 && h[2] <= 1);
        const double lf = _transparent_srgb_decode(f[0] / 255.0);
        const double lh = _transparent_srgb_decode(h[0] / 255.0);
        AT(fabs(lh - lf * 128.0 / 255.0) <= 0.012);
        if (lf >= 0.99)
            inside++;
    }
    AT(inside >= 32);
    dvz_free(ordinary_full.rgba);
    dvz_free(ordinary_half.rgba);
    return 0;
}



/**
 * Render one composite volume over a uniform red RGBA8 field into a transparent view.
 *
 * @param suite the test context
 * @param mode volume alpha mode
 * @param background whether the panel has a blue background with alpha 128
 * @param out owned capture
 * @return 0 on success, 1 when the GPU fixture is unavailable, -1 on failure
 */
static int _transparent_render_volume(
    TstContext* suite, DvzAlphaMode mode, bool background, TransparentCapture* out)
{
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return -1;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel =
        figure != NULL ? dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f}) : NULL;
    DvzVisual* volume = dvz_volume(scene, 0);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_COLOR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    DvzColor voxels[8] = {0};
    for (uint32_t i = 0; i < 8; i++)
        voxels[i] = (DvzColor){255, 0, 0, 64};
    DvzFieldDataView view = {
        DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
        .data = voxels,
        .bytes_per_row = 2 * sizeof(DvzColor),
        .rows_per_image = 2,
    };
    bool ok = panel != NULL && volume != NULL && field != NULL &&
              (!background ||
               dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 255, 128)) ==
                   DVZ_OK) &&
              dvz_sampled_field_set_data(field, &view) == DVZ_OK &&
              dvz_visual_set_field(volume, "field", field) == DVZ_OK &&
              dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_COMPOSITE) == 0 &&
              dvz_volume_set_opacity(volume, 0.15f) == 0 &&
              dvz_visual_set_alpha_mode(volume, mode) == 0 &&
              dvz_panel_add_visual(panel, volume, NULL) == 0;
    int rc = ok ? _transparent_capture(
                      suite, scene, figure, DVZ_VIEW_FLAGS_TRANSPARENT, 64, 64, 0, 0, out)
                : -1;
    dvz_scene_destroy(scene);
    return rc;
}



/**
 * Composite volumes already write associated color, so transparent output blends them with ONE
 * and normalizes a red volume to straight red at every partial alpha.
 *
 * Expectations, from independent equations: over transparent black every covered pixel is
 * straight red; with source alpha applied twice, a pixel of alpha a would read
 * 255 * encode(a) instead. Over a blue background of alpha ab, the measured alpha A gives the
 * volume alpha v = (A - ab) / (1 - ab), red = encode(v / A) and blue = encode(ab (1 - v) / A).
 * OPAQUE and BLENDED volumes follow the same equations.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_volume_composite_straight(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const DvzAlphaMode modes[2] = {DVZ_ALPHA_OPAQUE, DVZ_ALPHA_BLENDED};
    for (uint32_t m = 0; m < 2; m++)
    {
        TransparentCapture alone = {0};
        int rc = _transparent_render_volume(suite, modes[m], false, &alone);
        if (rc == 1)
            return 0;
        AT(rc == 0);
        const uint8_t* center = _pixel_at(alone.rgba, alone.width, alone.height, 32, 32);
        AT(center[3] >= 10 && center[3] <= 245);
        uint32_t covered = 0;
        for (uint64_t i = 0; i < (uint64_t)alone.width * alone.height; i++)
        {
            const uint8_t* px = &alone.rgba[4 * i];
            if (px[3] == 0)
                continue;
            AT(px[0] >= 250 && px[1] <= 3 && px[2] <= 3);
            covered++;
        }
        AT(covered >= 16);
        AT(_transparent_zero_alpha_has_zero_rgb(&alone));
        dvz_free(alone.rgba);

        TransparentCapture over = {0};
        AT(_transparent_render_volume(suite, modes[m], true, &over) == 0);
        const double background_alpha = 128.0 / 255.0;
        uint32_t checked = 0;
        for (uint64_t i = 0; i < (uint64_t)over.width * over.height; i++)
        {
            const uint8_t* px = &over.rgba[4 * i];
            if (px[3] <= 132 || px[3] >= 253)
                continue;
            const double alpha = px[3] / 255.0;
            const double volume_alpha = (alpha - background_alpha) / (1.0 - background_alpha);
            const double red = 255.0 * _transparent_srgb_encode(volume_alpha / alpha);
            const double blue =
                255.0 * _transparent_srgb_encode(background_alpha * (1.0 - volume_alpha) / alpha);
            AT(fabs(px[0] - red) <= 4.0);
            AT(fabs(px[2] - blue) <= 4.0);
            AT(px[1] <= 2);
            checked++;
        }
        AT(checked >= 16);
        dvz_free(over.rgba);
    }
    return 0;
}



/**
 * Add one BLENDED composite volume with a blend mode over a uniform RGBA8 color field.
 *
 * @param scene scene owning the visual
 * @param panel destination panel
 * @param voxel color of every voxel
 * @param opacity volume opacity
 * @param blend_mode volume blend mode
 * @param z_layer panel draw-order layer
 * @return whether the volume was added
 */
static bool _volume_blend_add(
    DvzScene* scene, DvzPanel* panel, DvzColor voxel, float opacity, DvzBlendMode blend_mode,
    int32_t z_layer)
{
    DvzVisual* volume = dvz_volume(scene, 0);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_COLOR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    DvzColor voxels[8] = {0};
    for (uint32_t i = 0; i < 8; i++)
        voxels[i] = voxel;
    DvzFieldDataView view = {
        DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
        .data = voxels,
        .bytes_per_row = 2 * sizeof(DvzColor),
        .rows_per_image = 2,
    };
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.z_layer = z_layer;
    return volume != NULL && field != NULL && dvz_sampled_field_set_data(field, &view) == DVZ_OK &&
           dvz_visual_set_field(volume, "field", field) == DVZ_OK &&
           dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_COMPOSITE) == 0 &&
           dvz_volume_set_step_count(volume, 64) == 0 &&
           dvz_volume_set_opacity(volume, opacity) == 0 &&
           dvz_visual_set_alpha_mode(volume, DVZ_ALPHA_BLENDED) == 0 &&
           dvz_visual_set_blend_mode(volume, blend_mode) == DVZ_OK &&
           dvz_panel_add_visual(panel, volume, &attach) == DVZ_OK;
}



/**
 * Add one BLENDED source-over composite volume over a uniform RGBA8 color field.
 *
 * @param scene scene owning the visual
 * @param panel destination panel
 * @param voxel color of every voxel
 * @param opacity volume opacity
 * @param z_layer panel draw-order layer
 * @return whether the volume was added
 */
static bool _volume_default_add(
    DvzScene* scene, DvzPanel* panel, DvzColor voxel, float opacity, int32_t z_layer)
{
    return _volume_blend_add(scene, panel, voxel, opacity, DVZ_BLEND_SOURCE_OVER, z_layer);
}



/**
 * Return the linear value of one captured sRGB byte.
 *
 * @param byte captured channel
 * @return linear channel
 */
static double _volume_default_linear(uint8_t byte)
{
    return _transparent_srgb_decode(byte / 255.0);
}



/**
 * A BLENDED red volume over an opaque blue background follows associated source-over.
 *
 * The volume writes associated (v, 0, 0, v) for an unknown medium opacity v. Associated
 * source-over gives linear red v and blue 1 - v, so red + blue = 1 in linear light. The old
 * SRC_ALPHA blend gave red v * v, so the sum was 1 - v (1 - v), at least 0.09 short for every v the
 * test accepts. The default capture stays opaque.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_volume_blended_over_background(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 255, 255)) == DVZ_OK);
    AT(_volume_default_add(scene, panel, (DvzColor){255, 0, 0, 255}, 0.175f, 0));
    TransparentCapture capture = {0};
    int rc = _transparent_capture(suite, scene, figure, 0, 64, 64, 0, 0, &capture);
    if (rc == 1)
    {
        dvz_scene_destroy(scene);
        return 0;
    }
    AT(rc == 0);

    uint32_t measured = 0;
    for (uint64_t i = 0; i < (uint64_t)capture.width * capture.height; i++)
    {
        const uint8_t* px = &capture.rgba[4 * i];
        AT(px[3] == 255);
        AT(px[1] <= 2);
        const double red = _volume_default_linear(px[0]);
        const double blue = _volume_default_linear(px[2]);
        AT(fabs(red + blue - 1.0) <= 0.02);
        if (blue >= 0.1 && blue <= 0.9)
            measured++;
    }
    // The fixture is meaningful only if enough pixels have a partial medium opacity.
    const uint8_t* center = _pixel_at(capture.rgba, capture.width, capture.height, 32, 32);
    const double center_blue = _volume_default_linear(center[2]);
    AT(center_blue >= 0.1 && center_blue <= 0.9);
    AT(measured >= 64);
    dvz_free(capture.rgba);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Two identical BLENDED volumes follow ordered associated source-over in both z-layer orders.
 *
 * Both volumes have the same field alpha, opacity and box, so both write opacity v at each pixel.
 * Over opaque black, the top color reads v and the bottom color v (1 - v) in linear light. The old
 * SRC_ALPHA blend gave v^2 and v^2 (1 - v), which misses top (1 - top) by more than 0.05 for every
 * top value the test accepts.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_volume_blended_layer_order(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    for (uint32_t red_on_top = 0; red_on_top < 2; red_on_top++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        AT(figure != NULL);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        AT(panel != NULL);
        AT(dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
        AT(_volume_default_add(
            scene, panel, (DvzColor){255, 0, 0, 255}, 0.175f, red_on_top ? 2 : 1));
        AT(_volume_default_add(
            scene, panel, (DvzColor){0, 255, 0, 255}, 0.175f, red_on_top ? 1 : 2));
        TransparentCapture capture = {0};
        int rc = _transparent_capture(suite, scene, figure, 0, 64, 64, 0, 0, &capture);
        if (rc == 1)
        {
            dvz_scene_destroy(scene);
            return 0;
        }
        AT(rc == 0);

        const uint32_t top_channel = red_on_top ? 0 : 1;
        const uint32_t bottom_channel = red_on_top ? 1 : 0;
        uint32_t measured = 0;
        for (uint64_t i = 0; i < (uint64_t)capture.width * capture.height; i++)
        {
            const uint8_t* px = &capture.rgba[4 * i];
            AT(px[3] == 255);
            AT(px[2] <= 2);
            const double top = _volume_default_linear(px[top_channel]);
            const double bottom = _volume_default_linear(px[bottom_channel]);
            if (top < 0.25 || top > 0.85)
                continue;
            AT(fabs(bottom - top * (1.0 - top)) <= 0.015);
            measured++;
        }
        AT(measured >= 64);
        dvz_free(capture.rgba);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * A BLENDED volume stops at an opaque depth-tested mesh and blends over it as associated
 * source-over.
 *
 * A blue quad at z = 0.1 hides the back of a red volume. Inside the quad only the front part
 * contributes, with opacity vf: linear red vf and blue 1 - vf, so red + blue = 1. Outside the
 * quad the whole ray contributes over black, so its red exceeds vf. The old SRC_ALPHA blend gave
 * red vf * vf inside the quad.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_volume_blended_against_mesh_depth(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    AT(panel != NULL);
    AT(dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 0, 255)) == DVZ_OK);
    AT(_app_primitive_add_quad(
           scene, panel, -0.65f, 0.65f, -0.65f, 0.65f, 0.1f, (DvzColor){0, 0, 255, 255},
           DVZ_ALPHA_OPAQUE, true) != NULL);
    AT(_volume_default_add(scene, panel, (DvzColor){255, 0, 0, 255}, 0.175f, 0));
    TransparentCapture capture = {0};
    int rc = _transparent_capture(suite, scene, figure, 0, 64, 64, 0, 0, &capture);
    if (rc == 1)
    {
        dvz_scene_destroy(scene);
        return 0;
    }
    AT(rc == 0);

    const uint8_t* inside = _pixel_at(capture.rgba, capture.width, capture.height, 32, 32);
    const uint8_t* outside = _pixel_at(capture.rgba, capture.width, capture.height, 4, 32);
    AT(inside[3] == 255 && outside[3] == 255);
    const double front = 1.0 - _volume_default_linear(inside[2]);
    AT(front >= 0.05 && front <= 0.9);
    AT(fabs(_volume_default_linear(inside[0]) - front) <= 0.02);
    AT(inside[1] <= 2);
    AT(outside[2] <= 2);
    AT(_volume_default_linear(outside[0]) >= front + 0.05);
    dvz_free(capture.rgba);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Capture red, or red and green, composite volumes in default opaque output.
 *
 * Every volume uses voxel alpha 255, opacity 0.175 and the same box, so each writes the same
 * medium opacity v at a pixel. With two layers, red and green use z layers 1 and 2 in the order
 * given by red_on_top.
 *
 * @param suite the test context
 * @param legacy whether the figure uses the legacy sRGB blend pipeline
 * @param background opaque panel background
 * @param blend_mode blend mode of every volume
 * @param layers number of volumes, 1 (red) or 2 (red and green)
 * @param red_on_top whether red is drawn after green when there are two layers
 * @param out output capture, owned by the caller on success
 * @return 0 on success, 1 when the GPU is unavailable, -1 on failure
 */
static int _volume_additive_capture(
    TstContext* suite, bool legacy, DvzColor background, DvzBlendMode blend_mode, uint32_t layers,
    bool red_on_top, TransparentCapture* out)
{
    ANN(out);
    DvzScene* scene = dvz_scene();
    if (scene == NULL)
        return -1;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel =
        figure != NULL ? dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f}) : NULL;
    const DvzColor red = {255, 0, 0, 255};
    const DvzColor green = {0, 255, 0, 255};
    bool ok = panel != NULL &&
              dvz_figure_set_color_pipeline(
                  figure, legacy ? DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND
                                 : DVZ_COLOR_PIPELINE_LINEAR_SRGB) == DVZ_OK &&
              dvz_panel_set_background_color(panel, background) == DVZ_OK;
    if (ok && layers == 1)
        ok = _volume_blend_add(scene, panel, red, 0.175f, blend_mode, 0);
    else if (ok)
        ok = _volume_blend_add(scene, panel, red, 0.175f, blend_mode, red_on_top ? 2 : 1) &&
             _volume_blend_add(scene, panel, green, 0.175f, blend_mode, red_on_top ? 1 : 2);
    int rc = ok ? _transparent_capture(suite, scene, figure, 0, 64, 64, 0, 0, out) : -1;
    dvz_scene_destroy(scene);
    return rc;
}



/**
 * Return the blend-space value of one captured byte.
 *
 * @param byte captured channel
 * @param legacy whether the capture used the legacy pipeline, which blends encoded values
 * @return linear value in default output, encoded value in legacy output
 */
static double _volume_additive_value(uint8_t byte, bool legacy)
{
    return legacy ? byte / 255.0 : _volume_default_linear(byte);
}



/**
 * A BLENDED additive red volume over an opaque blue background adds its associated color once.
 *
 * The volume writes associated (v, 0, 0, v) for an unknown medium opacity v. A source-over capture
 * of the same volume measures v as 1 - blue. Associated additive blending (ONE / ONE) then gives
 * red v and leaves blue at 1. The old SRC_ALPHA / ONE blend gave red v * v, at least 0.09 short
 * for every v the test measures. The check runs in the linear and the legacy pipeline, each in
 * its own blend space.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_volume_additive_over_background(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const DvzColor blue = {0, 0, 255, 255};
    for (uint32_t legacy = 0; legacy < 2; legacy++)
    {
        TransparentCapture ref = {0};
        int rc = _volume_additive_capture(
            suite, legacy, blue, DVZ_BLEND_SOURCE_OVER, 1, false, &ref);
        if (rc == 1)
            return 0;
        AT(rc == 0);
        TransparentCapture add = {0};
        rc = _volume_additive_capture(suite, legacy, blue, DVZ_BLEND_ADDITIVE, 1, false, &add);
        if (rc == 1)
        {
            dvz_free(ref.rgba);
            return 0;
        }
        AT(rc == 0);
        AT(add.width == ref.width && add.height == ref.height);

        uint32_t measured = 0;
        for (uint64_t i = 0; i < (uint64_t)add.width * add.height; i++)
        {
            const uint8_t* r = &ref.rgba[4 * i];
            const uint8_t* a = &add.rgba[4 * i];
            AT(r[3] == 255 && a[3] == 255);
            AT(r[1] <= 2 && a[1] <= 2);
            // The source-over reference must itself be associated source-over.
            const double v = 1.0 - _volume_additive_value(r[2], legacy);
            AT(fabs(_volume_additive_value(r[0], legacy) - v) <= 0.02);
            AT(a[2] >= 254);
            AT(fabs(_volume_additive_value(a[0], legacy) - v) <= 0.02);
            if (v >= 0.1 && v <= 0.9)
                measured++;
        }
        // The fixture is meaningful only if enough pixels have a partial medium opacity.
        const uint8_t* center = _pixel_at(ref.rgba, ref.width, ref.height, 32, 32);
        const double center_v = 1.0 - _volume_additive_value(center[2], legacy);
        AT(center_v >= 0.1 && center_v <= 0.9);
        AT(measured >= 64);
        dvz_free(ref.rgba);
        dvz_free(add.rgba);
    }
    return 0;
}



/**
 * Two BLENDED additive volumes add their associated colors once and in either z-layer order.
 *
 * A source-over capture of one red volume over opaque black measures its medium opacity v as the
 * red value. Red and green additive volumes with the same box then both read v, in both z-layer
 * orders: additive blending does not attenuate the layer below. The old SRC_ALPHA / ONE blend gave
 * v * v in both channels, a miss of at least 0.09 for every v the test measures. Associated
 * source-over would give the bottom layer v (1 - v), a miss of at least 0.04. The check runs in the
 * linear and the legacy pipeline, each in its own blend space.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_volume_additive_layers(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    const DvzColor black = {0, 0, 0, 255};
    for (uint32_t legacy = 0; legacy < 2; legacy++)
    {
        TransparentCapture ref = {0};
        int rc = _volume_additive_capture(
            suite, legacy, black, DVZ_BLEND_SOURCE_OVER, 1, false, &ref);
        if (rc == 1)
            return 0;
        AT(rc == 0);
        for (uint32_t red_on_top = 0; red_on_top < 2; red_on_top++)
        {
            TransparentCapture add = {0};
            rc = _volume_additive_capture(
                suite, legacy, black, DVZ_BLEND_ADDITIVE, 2, red_on_top, &add);
            if (rc == 1)
            {
                dvz_free(ref.rgba);
                return 0;
            }
            AT(rc == 0);
            AT(add.width == ref.width && add.height == ref.height);

            uint32_t measured = 0;
            for (uint64_t i = 0; i < (uint64_t)add.width * add.height; i++)
            {
                const uint8_t* r = &ref.rgba[4 * i];
                const uint8_t* a = &add.rgba[4 * i];
                AT(r[3] == 255 && a[3] == 255);
                AT(a[2] <= 2);
                const double v = _volume_additive_value(r[0], legacy);
                AT(fabs(_volume_additive_value(a[0], legacy) - v) <= 0.02);
                AT(fabs(_volume_additive_value(a[1], legacy) - v) <= 0.02);
                if (v >= 0.2 && v <= 0.9)
                    measured++;
            }
            AT(measured >= 64);
            dvz_free(add.rgba);
        }
        dvz_free(ref.rgba);
    }
    return 0;
}



/**
 * Queries bypass output conversion: a transparent view resolves the same hit and miss as an
 * opaque view for an OPAQUE point with partial authored alpha. Query targets keep their own
 * identity formats and never receive the alpha-one fragment variant.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_app_transparent_query_bypass(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_APP_REQUIRE_VKLITE(suite);

    for (uint32_t transparent = 0; transparent < 2; transparent++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        AT(figure != NULL);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
        AT(panel != NULL);
        AT(_transparent_add_point(
            scene, panel, (DvzColor){255, 0, 0, 128}, 20.0f, DVZ_ALPHA_OPAQUE));
        DvzApp* app = _app_test_create(suite, scene);
        if (app == NULL)
        {
            dvz_scene_destroy(scene);
            return 0;
        }
        DvzViewDesc desc = dvz_view_desc(DVZ_VIEW_OFFSCREEN);
        DvzViewSizeDesc size = dvz_view_size_desc_framebuffer_px(64, 64);
        desc.size_policy = size.policy;
        desc.size_width = size.width;
        desc.size_height = size.height;
        desc.size_strict_framebuffer_size = size.strict_framebuffer_size;
        desc.flags = transparent ? DVZ_VIEW_FLAGS_TRANSPARENT : 0;
        DvzView* view = dvz_view(app, figure, &desc);
        AT(view != NULL);
        AT(dvz_view_render_once(view) >= 0);

        const double xs[2] = {32.0, 2.0};
        for (uint32_t q = 0; q < 2; q++)
        {
            AT(dvz_panel_query_px(
                   panel, xs[q], xs[q],
                   &(DvzQueryRequest){
                       DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 200 + q,
                       .target = DVZ_SCENE_TARGET_ITEM}) == 0);
            dvz_view_request_frame(view);
            AT(dvz_view_render_once(view) >= 0);
            DvzQueryResult result = {0};
            AT(dvz_scene_poll_query(scene, &result));
            AT(result.request_id == 200 + q);
            // The center hits item 0 of the point; the empty corner misses.
            AT(result.hit == (q == 0));
            if (q == 0)
                AT(result.resolved_id == 0);
            AT(!dvz_scene_poll_query(scene, &result));
        }
        dvz_app_destroy(app);
        dvz_scene_destroy(scene);
    }
    return 0;
}


#endif


/**
 * Register scene app tests.
 *
 * @param suite the active test suite
 * @return 0 on success
 */
int test_scene_app(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene";

    TST_MODULE(suite, "scene");
    TST_GROUP("app-offscreen");

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    tst_suite_register_fixture(
        suite, TST_SCENE_APP_GPU_FIXTURE, TST_FIXTURE_SCOPE_PROCESS, _app_gpu_fixture_create,
        _app_gpu_fixture_destroy);

    TST_SCENE_APP_SHARED_CASE(test_app_offscreen);
    TST_SCENE_APP_SHARED_CASE(test_app_view_capabilities);
    TST_SCENE_APP_SHARED_CASE(test_app_view_desc_offscreen_scale);
    TST_SCENE_APP_SHARED_CASE(test_app_view_desc_offscreen_exact_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_small_view_clamps_layout);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_small_aligned_grid);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_scheduler_sees_scene_dirty_without_request);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_frame_callback_enables_continuous_scheduler);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_paused_view_does_not_exhaust_frames);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_interaction_demand_is_view_scoped);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_query_requests_notify_hosted_callback);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_shared_scene_request_frame_subscribers);
    TST_SCENE_APP_CASE(
        test_app_offscreen_reopen_same_scene_first_frame, TST_SCENE_APP_GPU_RES,
        TST_ISOLATION_SERIAL);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_timer_advances_in_app_run);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_timer_advances_in_render_once);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_render_enabled_gate);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_draw_failure_retries);
    TST_SCENE_APP_SHARED_CASE(test_view_panel_panzoom_helper);
    TST_SCENE_APP_SHARED_CASE(test_view_connects_prebound_panel_controller);
#if defined(DVZ_HAS_GLFW) && DVZ_HAS_GLFW
    TST_SCENE_APP_EXEMPT_CASE(
        test_app_external_surface_release_waits,
        TST_SCENE_APP_GPU_RES | TST_RES_GLFW | TST_RES_ENV, TST_ISOLATION_PROCESS);
#endif
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_panel_three_visuals_all_drawn);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_point_depth_orders_overlap);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_wboit_mesh_order_independent_layers);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_wboit_nonzero_panel_origin);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_sampled_plane_mask_depth);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_sampled_plane_wboit);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_sampled_plane_material);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_opaque_sphere_alpha_preserves_coverage);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_source_over_mesh_depth_and_blend);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_additive_mesh_blend);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_depth_peel_effective_alpha);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_mesh_ao_effective_alpha);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_depth_peel_mesh_two_layers);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_depth_peel_mesh_three_layers);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_scene_occlusion_hidden_alpha);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_source_over_scene_occlusion_matrix);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_point_depth_cue_darkens_far);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_point_default_edge_has_fractional_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_clips_behind_camera);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_segment_rows_keep_style);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_segment_window_seams_keep_style);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_preserves_lateral_stroke_overlap);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_preserves_rotated_cap_overlap);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_preserves_miter_join_overlap);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_join_has_no_center_gap);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_join_modes_are_ordered);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_round_degenerate_envelope);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_nonfinite_rows_break_stroke);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_round_alpha_subdivision);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_dense_spike_reaches_extrema);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_joins_apply_alpha_once);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_miter_limit_falls_back_to_bevel);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_tapered_join_keeps_coverage);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_near_reversal_miter_limit);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_join_alpha_at_pixel_centers);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_join_near_plane_neighbour);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_far_joint_miter_reaches_view);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_owned_raster_boundary);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_empty_raster_panel);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_raster_viewport_offset);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_far_joint_bodies_share_ownership);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_far_joint_depth_ownership);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_depth_fringe_msaa);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_path_closed_star_seam_has_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_pixel_square_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_points_edl_renders);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_points_edl_changes_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_points_edl_strength_changes_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_points_edl_projection_stable);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_mesh_ao_affects_ambient_lighting);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_sphere_gtao_darkens_contact);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_gtao_projection_zoom_stability);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_gtao_panel_locality);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_gtao_resize_stability);
    TST_SCENE_APP_CASE(
        test_app_offscreen_records_dvzr_frames,
        TST_SCENE_APP_GPU_RES | TST_RES_FILESYSTEM | TST_RES_ENV, TST_ISOLATION_PROCESS);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_image_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_colorbar_has_visible_ramp_and_labels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_text_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_sdf_text_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_text_block_raster_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_overlay_rich_card_has_visible_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_image_field_partial_update_changes_region);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_lit_primitive_depth_orders_overlap);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_lit_primitive_depth_cue_darkens_far);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_standard_roughness_changes_highlight);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_standard_metallic_suppresses_diffuse);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_standard_emissive_survives_unlit_scene);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_mesh_renders_nonblank);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_rotated_mesh_depth_orders_faces);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_camera_arcball_mesh_renders_cube);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_shared_field_mixed_runtime_updates);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_retained_render_second_frame);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_image_retained_render_second_frame);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_resize_reuses_runtime_with_mesh_and_image);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_query_request_steady_state);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_query_observes_submitted_geometry_before_callback);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_gsp_first_slice_smoke);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_gsp_image_nearest_point_no_stroke_smoke);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_image_hanning_matches_agg_model);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_two_panel_points_light_both_halves);
    TST_SCENE_APP_SHARED_CASE(
        test_app_offscreen_marker_query_selection_preserves_vertical_orientation);
    TST_SCENE_APP_SHARED_CASE(
        test_app_offscreen_pixel_query_selection_preserves_vertical_orientation);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_clear_color);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_midgray_srgb_readback);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_legacy_srgb_blend_readback);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_legacy_external_srgb_target);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_linear_color_field_not_decoded);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_alpha_over_nonblack_linear);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_colormap_srgb_lut_linear_blend);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_slice_renders_field);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_rgba_srgb_linear_blend);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_mip_renders_bright_slice);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_composite_renders_field);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_label_composite_renders_category);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_label_composite_renders_sparse_category);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_occlusion_slice_renders);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_occlusion_region_delta);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_occlusion_perspective_camera);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_slice_scene_occlusion_dimming);
    TST_SCENE_APP_CASE(
        test_app_offscreen_volume_slice_mesh_scene_occlusion_toggle,
        TST_SCENE_APP_GPU_RES | TST_RES_LOG_CAPTURE, TST_ISOLATION_PROCESS);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_depth_occluded_by_primitive);
    TST_SCENE_APP_SHARED_CASE(test_app_capture_rejects_wrong_dimensions);
    TST_SCENE_APP_SHARED_CASE(test_app_capture_rejects_undersized_buffer);

    TST_GROUP("app-offscreen-shared");
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_clear_color);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_view_policy);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_empty_margins_resize);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_disc_rim_is_straight);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_background_behind_disc);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_translucent_layers_both_orders);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_matches_opaque_over_clear);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_opaque_alpha_policy);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_mask_msaa_coverage);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_msaa_point_rim);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_background_order);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_tiny_alpha);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_path_alpha_policy);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_volume_composite_straight);
    TST_SCENE_APP_SHARED_CASE(test_app_volume_blended_over_background);
    TST_SCENE_APP_SHARED_CASE(test_app_volume_blended_layer_order);
    TST_SCENE_APP_SHARED_CASE(test_app_volume_blended_against_mesh_depth);
    TST_SCENE_APP_SHARED_CASE(test_app_volume_additive_over_background);
    TST_SCENE_APP_SHARED_CASE(test_app_volume_additive_layers);
    TST_SCENE_APP_SHARED_CASE(test_app_transparent_query_bypass);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_pixel_square_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_image_has_nonblank_pixels);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_mesh_renders_nonblank);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_panel_three_visuals_all_drawn);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_two_panel_points_light_both_halves);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_point_depth_orders_overlap);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_point_depth_cue_darkens_far);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_lit_primitive_depth_orders_overlap);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_lit_primitive_depth_cue_darkens_far);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_slice_renders_field);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_mip_renders_bright_slice);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_composite_renders_field);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_label_composite_renders_category);
    TST_SCENE_APP_SHARED_CASE(test_app_offscreen_volume_label_composite_renders_sparse_category);

    TST_GROUP("scientific-3d");
    _test_scientific_contracts_register(suite, tags);
    _test_scientific_oit_register(suite, tags);
    _test_scientific_points_register(suite, tags);
    _test_path_rectangle_register(suite, tags);
    _test_surface_quads_register(suite, tags);
    _test_stock_marker_register(suite, tags);
    _test_marker_symbols_register(suite, tags);
    _test_marker_query_register(suite, tags);
    _test_scientific_planes_register(suite, tags);
    _test_scientific_queries_register(suite, tags);
    _test_paint_queries_register(suite, tags);
    _test_scientific_freshness_register(suite, tags);
    _test_path_envelope_query_gpu_register(suite, tags);
    _test_path_envelope_lifecycle_gpu_register(suite, tags);
    _test_path_dash_gpu_register(suite, tags);
    _test_axis_scale_gpu_register(suite, tags);
    _test_axes3d_gpu_register(suite, tags);
#endif

    return 0;
}
