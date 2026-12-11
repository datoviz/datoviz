/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Panel paint order (2D painter order) regressions                                             */
/*************************************************************************************************/

/* Pixel expectations follow explicit source-over equations. LINEAR_SRGB blends linear light:
 * out = a * lin(src) + (1 - a) * dst, encoded to sRGB bytes. LEGACY_SRGB_BLEND blends the
 * encoded values directly: out = a * src + (1 - a) * dst. Each pipeline is checked against its
 * own equation; the tests also assert that the two equations give different bytes for the same
 * scene, so a pass in one mode never stands in for the other. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "../../drp2/_stream.h"
#include "core/generated_visual_policy.h"
#include "datoviz/drp2.h"
#include "datoviz/scene.h"
#include "datoviz/vk/gpu_ctx.h"
#include "domain/field_internal.h"
#include "render_contract/render_contract.h"
#include "helpers.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/_visual_internal.h"
#include "visuals/_visual_pipeline.h"
#include "visuals/registry/registry.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define PO_SIZE  64
#define PO_BYTES (PO_SIZE * PO_SIZE * 4)
#define PO_TOL   2



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

typedef enum
{
    PO_TRIANGLES = 0,
    PO_IMAGE,
    PO_MARKER,
    PO_PATH,
} PoKind;

typedef struct
{
    double rgb[3]; /* working-space value: linear light, or encoded for the legacy pipeline */
} PoWork;



/*************************************************************************************************/
/*  Source-over reference                                                                        */
/*************************************************************************************************/

static double _po_srgb_to_linear(double c)
{
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}



static double _po_linear_to_srgb(double c)
{
    c = c < 0 ? 0 : (c > 1 ? 1 : c);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}



/**
 * Composite one straight-alpha sRGB-authored color over a working-space destination.
 *
 * @param legacy whether the legacy encoded-value equation applies
 * @param dst destination working value, updated in place
 * @param src authored source color
 */
static void _po_over(bool legacy, PoWork* dst, DvzColor src)
{
    const double a = src.a / 255.0;
    const uint8_t c[3] = {src.r, src.g, src.b};
    for (uint32_t i = 0; i < 3; i++)
    {
        double s = c[i] / 255.0;
        if (!legacy)
            s = _po_srgb_to_linear(s);
        dst->rgb[i] = a * s + (1.0 - a) * dst->rgb[i];
    }
}



/**
 * Encode a working value to the expected output byte.
 *
 * @param legacy whether working values are already encoded
 * @param work working value
 * @param channel RGB channel index
 * @return expected sRGB byte
 */
static int _po_byte(bool legacy, const PoWork* work, uint32_t channel)
{
    double v = legacy ? work->rgb[channel] : _po_linear_to_srgb(work->rgb[channel]);
    v = v < 0 ? 0 : (v > 1 ? 1 : v);
    return (int)lround(v * 255.0);
}



/**
 * Return whether a pixel matches an expected working value within the test tolerance.
 *
 * @param pixel RGBA8 pixel
 * @param legacy pipeline of the expectation
 * @param expected expected working value
 * @param label log label
 * @return whether all three channels match
 */
static bool _po_match(const uint8_t* pixel, bool legacy, const PoWork* expected, const char* label)
{
    int e[3] = {0};
    bool ok = true;
    for (uint32_t i = 0; i < 3; i++)
    {
        e[i] = _po_byte(legacy, expected, i);
        ok = ok && abs((int)pixel[i] - e[i]) <= PO_TOL;
    }
    log_info(
        "paint order %s: RGB=%u,%u,%u expected=%d,%d,%d (%s)%s", label, pixel[0], pixel[1],
        pixel[2], e[0], e[1], e[2], legacy ? "legacy" : "linear", ok ? "" : " MISMATCH");
    return ok;
}



/**
 * Return whether two expectations are distinguishable beyond the tolerance on some channel.
 *
 * @param la pipeline of the first expectation
 * @param a first expectation
 * @param lb pipeline of the second expectation
 * @param b second expectation
 * @return whether some channel differs by more than twice the tolerance
 */
static bool _po_distinct(bool la, const PoWork* a, bool lb, const PoWork* b)
{
    for (uint32_t i = 0; i < 3; i++)
        if (abs(_po_byte(la, a, i) - _po_byte(lb, b, i)) > 2 * PO_TOL)
            return true;
    return false;
}



/*************************************************************************************************/
/*  Scene helpers                                                                                */
/*************************************************************************************************/

/**
 * Add one axis-aligned colored rectangle in VIEW coordinates as the requested visual kind.
 *
 * @param scene owning scene
 * @param kind visual family
 * @param x0 left NDC
 * @param y0 bottom NDC
 * @param x1 right NDC
 * @param y1 top NDC
 * @param color authored RGBA
 * @param alpha_mode alpha mode
 * @return the visual, or NULL on setup failure
 */
static DvzVisual* _po_rect_visual(
    DvzScene* scene, PoKind kind, float x0, float y0, float x1, float y1, DvzColor color,
    DvzAlphaMode alpha_mode)
{
    DvzVisual* visual = NULL;
    bool ok = true;
    switch (kind)
    {
    case PO_TRIANGLES:
    {
        visual = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        const vec3 pos[6] = {{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0},
                             {x0, y0, 0}, {x1, y1, 0}, {x0, y1, 0}};
        const DvzColor colors[6] = {color, color, color, color, color, color};
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        material.alpha_mode = alpha_mode;
        ok = visual != NULL && dvz_visual_set_data(visual, "position", pos, 6) == DVZ_OK &&
             dvz_visual_set_data(visual, "color", colors, 6) == DVZ_OK &&
             dvz_visual_set_material(visual, &material) == DVZ_OK;
        break;
    }
    case PO_IMAGE:
    {
        visual = dvz_image(scene, 0);
        const vec3 pos[4] = {{x0, y0, 0}, {x0, y1, 0}, {x1, y0, 0}, {x1, y1, 0}};
        const vec2 uv[4] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
        const DvzColor texture[4] = {color, color, color, color};
        ok = visual != NULL && dvz_visual_set_data(visual, "position", pos, 4) == DVZ_OK &&
             dvz_visual_set_data(visual, "texcoords", uv, 4) == DVZ_OK &&
             _scene_visual_set_texture_rgba8(
                 visual, (const uint8_t*)texture, 2, 2, sizeof(texture)) == DVZ_OK;
        break;
    }
    case PO_MARKER:
    {
        visual = dvz_marker(scene, 0);
        const vec3 pos[1] = {{0.5f * (x0 + x1), 0.5f * (y0 + y1), 0}};
        const float diameter[1] = {0.5f * (x1 - x0) * PO_SIZE};
        const float angle[1] = {0};
        const uint32_t symbol[1] = {DVZ_SYMBOL_SQUARE};
        ok = visual != NULL && dvz_visual_set_data(visual, "position", pos, 1) == DVZ_OK &&
             dvz_visual_set_data(visual, "color", &color, 1) == DVZ_OK &&
             dvz_visual_set_data(visual, "diameter_px", diameter, 1) == DVZ_OK &&
             dvz_visual_set_data(visual, "angle", angle, 1) == DVZ_OK &&
             dvz_visual_set_data(visual, "symbol", symbol, 1) == DVZ_OK;
        break;
    }
    case PO_PATH:
    {
        /* A horizontal stroke whose width covers the requested vertical extent. */
        visual = dvz_path(scene, 0);
        const float y = 0.5f * (y0 + y1);
        const vec3 pos[2] = {{x0, y, 0}, {x1, y, 0}};
        const DvzColor colors[2] = {color, color};
        const float width[2] = {0.5f * (y1 - y0) * PO_SIZE, 0.5f * (y1 - y0) * PO_SIZE};
        ok = visual != NULL && dvz_visual_set_data(visual, "position", pos, 2) == DVZ_OK &&
             dvz_visual_set_data(visual, "color", colors, 2) == DVZ_OK &&
             dvz_visual_set_data(visual, "line_width", width, 2) == DVZ_OK &&
             dvz_path_set_caps(visual, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK;
        break;
    }
    default:
        return NULL;
    }
    ok = ok && dvz_visual_set_alpha_mode(visual, alpha_mode) == DVZ_OK;
    return ok ? visual : NULL;
}



/**
 * Attach a visual in fixed VIEW coordinates.
 *
 * @param panel receiving panel
 * @param visual visual
 * @param z_layer attachment z layer
 * @return whether the attachment succeeded
 */
static bool _po_attach(DvzPanel* panel, DvzVisual* visual, int32_t z_layer)
{
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_VIEW;
    attach.controller_mode = DVZ_CONTROLLER_FIXED;
    attach.z_layer = z_layer;
    return visual != NULL && dvz_panel_add_visual(panel, visual, &attach) == DVZ_OK;
}



/**
 * Create a figure with one panel at a normalized rectangle.
 *
 * @param scene owning scene
 * @param out_figure output figure, reused when not NULL on input
 * @param x normalized left
 * @param width normalized width
 * @param order panel paint order
 * @return the panel
 */
static DvzPanel*
_po_panel(DvzScene* scene, DvzFigure** out_figure, float x, float width, DvzPanelPaintOrder order)
{
    if (*out_figure == NULL)
        *out_figure = dvz_figure(scene, PO_SIZE, PO_SIZE, 0);
    if (*out_figure == NULL)
        return NULL;
    DvzPanel* panel =
        dvz_panel(*out_figure, &(DvzPanelDesc){.x = x, .y = 0, .width = width, .height = 1});
    if (panel == NULL || dvz_panel_set_paint_order(panel, order) != DVZ_OK)
        return NULL;
    return panel;
}



/**
 * Emit a figure and return whether emission succeeded, collecting diagnostics.
 *
 * @param figure figure
 * @param report diagnostic report, initialized by the caller
 * @return whether a stream was produced
 */
static bool _po_emits(DvzFigure* figure, DvzDiagnosticReport* report)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    // Enough for the PHASED WBOIT control; SOURCE order must still refuse it.
    caps.max_color_attachments = 4;
    caps.render_target_format_rgba16float = true;
    caps.render_target_format_r16float = true;
    caps.supports_render_target_sampling = true;
    DvzFramePlanEmitConfig config = dvz_frame_plan_emit_config();
    config.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    config.color_target_format = DVZ_FORMAT_R8G8B8A8_SRGB;
    config.target_width = PO_SIZE;
    config.target_height = PO_SIZE;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, report, &config);
    if (stream == NULL)
    {
        for (uint32_t i = 0; i < dvz_diagnostic_report_count(report); i++)
            log_info("paint order emission: %s", dvz_diagnostic_report_get(report, i));
        return false;
    }
    _test_scene_stream_destroy(stream);
    return true;
}



/**
 * Return whether a diagnostic report contains a substring.
 *
 * @param report report
 * @param needle substring
 * @return whether some diagnostic contains the substring
 */
static bool _po_report_contains(const DvzDiagnosticReport* report, const char* needle)
{
    for (uint32_t i = 0; i < dvz_diagnostic_report_count(report); i++)
    {
        const char* message = dvz_diagnostic_report_get(report, i);
        if (message != NULL && strstr(message, needle) != NULL)
            return true;
    }
    return false;
}



#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
/*************************************************************************************************/
/*  GPU capture                                                                                  */
/*************************************************************************************************/

typedef struct
{
    DvzGpuCtx* ctx;
    DvzDrp2Runtime* runtime;
    uint32_t serial;
    bool keep_runtime; /* reuse the runtime: later captures continue the same figure's frames */
    /* WGSL export mode: emit WebGPU streams with a readback instead of rendering natively. */
    bool wgsl;
    const char* export_dir; /* optional output directory for streams and expectations */
    FILE* manifest;         /* expectation lines, one JSON object per probe */
    char name[64];          /* current stream name */
} PoCapture;

bool _dvz_drp2_runtime_vklite_download_buffer(
    DvzDrp2Runtime* runtime, uint64_t buffer_id, uint64_t offset, uint64_t size, void* out);



/**
 * Create a GPU context with the rendering features needed by scene streams.
 *
 * @param suite active test context
 * @return owned context, or NULL when unavailable
 */
static DvzGpuCtx* _po_gpu(TstContext* suite)
{
    if (!_scene_vklite_runtime_available())
        return NULL;
    DvzGpuCtxConfig config = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true,
        .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&config, &features);
    return dvz_gpu_ctx(&config);
}



/**
 * Emit a figure as a WebGPU (WGSL) DRP2 stream with a final color-target readback.
 *
 * The stream is written to the export directory when one is set, for browser replay.
 *
 * @param capture capture state in WGSL export mode
 * @param figure figure to emit
 * @param legacy whether to select the legacy encoded-value blend pipeline
 * @return whether emission and serialization succeeded
 */
static bool _po_export_wgsl(PoCapture* capture, DvzFigure* figure, bool legacy)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    caps.shader_format_wgsl = true;
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig config = dvz_frame_plan_emit_config();
    config.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    // Like the browser route: linear content lands in an rgba16float working texture that
    // presentation encodes to sRGB; legacy output stores encoded values in a UNORM target.
    config.color_target_format =
        legacy ? DVZ_FORMAT_R8G8B8A8_UNORM : DVZ_FORMAT_R16G16B16A16_SFLOAT;
    const uint32_t bpp = legacy ? 4 : 8;
    config.color_pipeline =
        legacy ? DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND : DVZ_COLOR_PIPELINE_LINEAR_SRGB;
    config.target_width = PO_SIZE;
    config.target_height = PO_SIZE;
    config.clear_color[0] = config.clear_color[1] = config.clear_color[2] = 0.0f;
    config.clear_color[3] = 1.0f;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &config);
    if (stream == NULL || dvz_diagnostic_report_count(&report) != 0)
    {
        for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
            log_warn("paint order WGSL emission: %s", dvz_diagnostic_report_get(&report, i));
        if (stream != NULL)
            _test_scene_stream_destroy(stream);
        return false;
    }
    uint64_t target = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
        if (command->type == DVZ_DRP2_COMMAND_BEGIN_RENDER_PASS)
            target = command->u.begin_render_pass.texture_id;
    }
    // Ids far above the emitter's range; the browser runner maps the buffer after submission.
    const uint64_t base = 900000;
    bool ok = target != 0 &&
              dvz_drp2_stream_create_buffer(
                  stream, base, PO_SIZE * PO_SIZE * bpp,
                  DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ) &&
              dvz_drp2_stream_begin_command_encoder(stream, base + 1) &&
              dvz_drp2_stream_copy_texture_to_buffer(
                  stream, base + 1, target, base, 0, PO_SIZE, PO_SIZE, PO_SIZE * bpp, PO_SIZE) &&
              dvz_drp2_stream_finish_command_encoder(stream, base + 1, base + 2) &&
              dvz_drp2_stream_queue_submit_readback(
                  stream, base + 2, base + 3, base, 0, PO_SIZE * PO_SIZE * bpp);
    char* json = ok ? dvz_drp2_stream_json(stream, capture->name) : NULL;
    ok = ok && json != NULL && strstr(json, "\"format\": \"wgsl\"") != NULL;
    if (ok && capture->export_dir != NULL)
    {
        char path[512];
        dvz_snprintf(path, sizeof(path), "%s/%s.json", capture->export_dir, capture->name);
        FILE* file = fopen(path, "wb");
        ok = file != NULL && fputs(json, file) >= 0;
        if (file != NULL)
            fclose(file);
    }
    dvz_drp2_stream_json_destroy(json);
    _test_scene_stream_destroy(stream);
    return ok;
}



/**
 * Record one browser pixel expectation for the current exported stream.
 *
 * @param capture capture state in WGSL export mode
 * @param legacy legacy pipeline selection
 * @param x pixel column, or UINT32_MAX to probe the brightest pixel of the image
 * @param y pixel row
 * @param expected expected working value
 * @param reject optional working value the pixel must not match
 * @param label probe label
 */
static void _po_expect(
    PoCapture* capture, bool legacy, uint32_t x, uint32_t y, const PoWork* expected,
    const PoWork* reject, const char* label)
{
    if (capture->manifest == NULL)
        return;
    if (x == UINT32_MAX)
        fprintf(capture->manifest, "{\"probe\":\"brightest\",");
    else
        fprintf(capture->manifest, "{\"x\":%u,\"y\":%u,", x, y);
    fprintf(
        capture->manifest,
        "\"stream\":\"%s\",\"legacy\":%s,\"format\":\"%s\",\"expected\":[%d,%d,%d]",
        capture->name, legacy ? "true" : "false", legacy ? "rgba8unorm" : "rgba16float", _po_byte(legacy, expected, 0),
        _po_byte(legacy, expected, 1), _po_byte(legacy, expected, 2));
    if (reject != NULL)
        fprintf(
            capture->manifest, ",\"reject\":[%d,%d,%d]", _po_byte(legacy, reject, 0),
            _po_byte(legacy, reject, 1), _po_byte(legacy, reject, 2));
    fprintf(capture->manifest, ",\"tolerance\":%d,\"label\":\"%s\"}\n", PO_TOL, label);
}



/**
 * Render a figure through the full scene stream and read back its final color target.
 *
 * The runtime is created per capture so legacy and linear pipelines never share pipelines.
 *
 * @param capture capture state
 * @param figure figure to render
 * @param legacy whether to select the legacy encoded-value blend pipeline
 * @param pixels output buffer of PO_BYTES bytes
 * @return whether emission, execution and readback succeeded
 */
static bool _po_capture(PoCapture* capture, DvzFigure* figure, bool legacy, uint8_t* pixels)
{
    if (capture->wgsl)
        return _po_export_wgsl(capture, figure, legacy);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.supports_color_blending = true;
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig config = dvz_frame_plan_emit_config();
    config.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    // Like the app, legacy output stores encoded working values in a UNORM target.
    config.color_target_format = legacy ? DVZ_FORMAT_R8G8B8A8_UNORM : DVZ_FORMAT_R8G8B8A8_SRGB;
    config.color_pipeline =
        legacy ? DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND : DVZ_COLOR_PIPELINE_LINEAR_SRGB;
    config.target_width = PO_SIZE;
    config.target_height = PO_SIZE;
    config.clear_color[0] = config.clear_color[1] = config.clear_color[2] = 0.0f;
    config.clear_color[3] = 1.0f;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &config);
    if (stream == NULL)
    {
        for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
            log_warn("paint order emission: %s", dvz_diagnostic_report_get(&report, i));
        return false;
    }
    uint64_t target = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(stream, i);
        // The last render pass targets presentation color after scene composition.
        if (command->type == DVZ_DRP2_COMMAND_BEGIN_RENDER_PASS)
            target = command->u.begin_render_pass.texture_id;
    }
    if (capture->runtime != NULL && !capture->keep_runtime)
    {
        dvz_drp2_runtime_destroy(capture->runtime);
        capture->runtime = NULL;
    }
    if (capture->runtime == NULL)
    {
        DvzDrp2RuntimeConfig runtime_config = dvz_drp2_runtime_vklite_config(
            dvz_gpu_ctx_device(capture->ctx), dvz_gpu_ctx_alloc(capture->ctx));
        capture->runtime = dvz_drp2_runtime_vklite(&runtime_config);
    }
    DvzDrp2Runtime* runtime = capture->runtime;
    const uint64_t buffer_id = 9601 + 10u * capture->serial;
    capture->serial++;
    bool ok = runtime != NULL && target != 0 && dvz_diagnostic_report_count(&report) == 0;
    if (ok)
    {
        DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
        ok = result.ok;
        if (!ok)
            log_warn(
                "paint order execution: code=%u command=%u", result.code, result.command_index);
    }
    DvzDrp2CommandStream* readback = dvz_drp2_stream();
    if (ok)
    {
        ok = dvz_drp2_stream_create_buffer(
                 readback, buffer_id, PO_BYTES,
                 DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ) &&
             dvz_drp2_stream_begin_command_encoder(readback, buffer_id + 1) &&
             dvz_drp2_stream_copy_texture_to_buffer(
                 readback, buffer_id + 1, target, buffer_id, 0, PO_SIZE, PO_SIZE, PO_SIZE * 4,
                 PO_SIZE) &&
             dvz_drp2_stream_finish_command_encoder(readback, buffer_id + 1, buffer_id + 2) &&
             dvz_drp2_stream_queue_submit(readback, buffer_id + 2, buffer_id + 3);
    }
    if (ok)
        ok = dvz_drp2_runtime_execute(runtime, readback).ok;
    if (ok)
        ok = _dvz_drp2_runtime_vklite_download_buffer(runtime, buffer_id, 0, PO_BYTES, pixels);
    ok = ok && dvz_gpu_ctx_error_count(capture->ctx) == 0;
    dvz_drp2_stream_destroy(readback);
    _test_scene_stream_destroy(stream);
    return ok;
}



/**
 * Release a capture context.
 *
 * @param capture capture state
 */
static void _po_capture_destroy(PoCapture* capture)
{
    if (capture->runtime != NULL)
        dvz_drp2_runtime_destroy(capture->runtime);
    capture->runtime = NULL;
    if (capture->ctx != NULL)
        dvz_gpu_ctx_destroy(capture->ctx);
    capture->ctx = NULL;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Render two overlapping translucent rectangles in a SOURCE panel in the given order.
 *
 * @param capture capture state
 * @param red_first whether red is attached before blue
 * @param legacy legacy pipeline selection
 * @param pixels output pixels
 * @return whether the capture succeeded
 */
static bool _po_two_translucent(PoCapture* capture, bool red_first, bool legacy, uint8_t* pixels)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE);
    DvzVisual* red = _po_rect_visual(
        scene, PO_TRIANGLES, -.75f, -.75f, .25f, .25f, (DvzColor){255, 0, 0, 153},
        DVZ_ALPHA_BLENDED);
    DvzVisual* blue = _po_rect_visual(
        scene, PO_TRIANGLES, -.25f, -.25f, .75f, .75f, (DvzColor){0, 64, 255, 102},
        DVZ_ALPHA_BLENDED);
    bool ok = panel != NULL && _po_attach(panel, red_first ? red : blue, 0) &&
              _po_attach(panel, red_first ? blue : red, 0) &&
              _po_capture(capture, figure, legacy, pixels);
    dvz_scene_destroy(scene);
    return ok;
}



/**
 * Verify translucent overlap follows source order and reverses with it, in both pipelines.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_translucent_reverses(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    const DvzColor red = {255, 0, 0, 153};
    const DvzColor blue = {0, 64, 255, 102};
    static uint8_t pixels[PO_BYTES];
    PoWork rb[2] = {0}, br[2] = {0}, red_only[2] = {0};
    for (uint32_t mode = 0; mode < 2; mode++)
    {
        const bool legacy = mode == 1;
        _po_over(legacy, &rb[mode], red);
        _po_over(legacy, &rb[mode], blue);
        _po_over(legacy, &br[mode], blue);
        _po_over(legacy, &br[mode], red);
        _po_over(legacy, &red_only[mode], red);
        /* Negative controls: the expectations must be order- and pipeline-distinguishable. */
        AT(_po_distinct(legacy, &rb[mode], legacy, &br[mode]));

        AT(_po_two_translucent(&capture, true, legacy, pixels));
        const uint8_t* overlap = _pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 32);
        AT(_po_match(overlap, legacy, &rb[mode], "red then blue overlap"));
        AT(!_po_match(overlap, legacy, &br[mode], "red then blue vs reversed equation"));
        const uint8_t* single = _pixel_at(pixels, PO_SIZE, PO_SIZE, 12, 12);
        const uint8_t* single_flip = _pixel_at(pixels, PO_SIZE, PO_SIZE, 12, 51);
        /* The red-only corner is either at row 12 or 51 depending on the y-axis direction. */
        AT(_po_match(single, legacy, &red_only[mode], "red only") ||
           _po_match(single_flip, legacy, &red_only[mode], "red only (flipped y)"));

        AT(_po_two_translucent(&capture, false, legacy, pixels));
        overlap = _pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 32);
        AT(_po_match(overlap, legacy, &br[mode], "blue then red overlap"));
        AT(!_po_match(overlap, legacy, &rb[mode], "blue then red vs reversed equation"));
    }
    /* The two colour pipelines are different equations; neither stands in for the other. */
    AT(_po_distinct(false, &rb[0], true, &rb[1]));
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Render a translucent rectangle and an opaque rectangle in a panel with a given order.
 *
 * @param capture capture state
 * @param order panel paint order
 * @param translucent_first whether the translucent visual is attached first
 * @param legacy legacy pipeline selection
 * @param pixels output pixels
 * @return whether the capture succeeded
 */
static bool _po_opaque_translucent(
    PoCapture* capture, DvzPanelPaintOrder order, bool translucent_first, bool legacy,
    uint8_t* pixels)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(scene, &figure, 0, 1, order);
    DvzVisual* fill = _po_rect_visual(
        scene, PO_TRIANGLES, -.75f, -.75f, .75f, .75f, (DvzColor){255, 0, 0, 128},
        DVZ_ALPHA_BLENDED);
    DvzVisual* line = _po_rect_visual(
        scene, PO_PATH, -.9f, -.25f, .9f, .25f, (DvzColor){0, 200, 0, 255}, DVZ_ALPHA_OPAQUE);
    bool ok = panel != NULL && _po_attach(panel, translucent_first ? fill : line, 0) &&
              _po_attach(panel, translucent_first ? line : fill, 0) &&
              _po_capture(capture, figure, legacy, pixels);
    dvz_scene_destroy(scene);
    return ok;
}



/**
 * Verify an opaque artist after a translucent one covers it, and the reverse tints it.
 *
 * The PHASED control keeps the historical result: the opaque line draws first and the earlier
 * translucent fill washes over it.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_opaque_after_translucent(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    const DvzColor fill = {255, 0, 0, 128};
    const DvzColor line = {0, 200, 0, 255};
    static uint8_t pixels[PO_BYTES];
    for (uint32_t mode = 0; mode < 2; mode++)
    {
        const bool legacy = mode == 1;
        PoWork line_on_top = {0}, fill_on_top = {0};
        _po_over(legacy, &line_on_top, fill);
        _po_over(legacy, &line_on_top, line);
        _po_over(legacy, &fill_on_top, line);
        _po_over(legacy, &fill_on_top, fill);
        AT(_po_distinct(legacy, &line_on_top, legacy, &fill_on_top));

        // SOURCE: translucent fill (z-order 2), then opaque line (z-order 3) covers it.
        AT(_po_opaque_translucent(&capture, DVZ_PANEL_PAINT_ORDER_SOURCE, true, legacy, pixels));
        const uint8_t* center = _pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 33);
        AT(_po_match(center, legacy, &line_on_top, "SOURCE fill then opaque line"));

        // SOURCE reverse: opaque line first, translucent fill tints it.
        AT(_po_opaque_translucent(&capture, DVZ_PANEL_PAINT_ORDER_SOURCE, false, legacy, pixels));
        center = _pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 33);
        AT(_po_match(center, legacy, &fill_on_top, "SOURCE opaque line then fill"));

        // PHASED control: the same source order still draws the opaque line first.
        AT(_po_opaque_translucent(&capture, DVZ_PANEL_PAINT_ORDER_PHASED, true, legacy, pixels));
        center = _pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 33);
        AT(_po_match(center, legacy, &fill_on_top, "PHASED fill then opaque line (control)"));
        AT(!_po_match(center, legacy, &line_on_top, "PHASED is not painter order"));
    }
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Render the four visual kinds stacked at the panel centre in a given order.
 *
 * @param capture capture state
 * @param kinds attachment order of the four kinds
 * @param colors colour per kind, indexed by PoKind
 * @param pixels output pixels
 * @return whether the capture succeeded
 */
static bool _po_mixed(
    PoCapture* capture, const PoKind* kinds, const DvzColor* colors, uint8_t* pixels)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE);
    bool ok = panel != NULL;
    for (uint32_t i = 0; ok && i < 4; i++)
    {
        const DvzColor color = colors[kinds[i]];
        DvzVisual* visual = _po_rect_visual(
            scene, kinds[i], -.5f, -.5f, .5f, .5f, color,
            color.a == 255 ? DVZ_ALPHA_OPAQUE : DVZ_ALPHA_BLENDED);
        ok = _po_attach(panel, visual, 0);
    }
    ok = ok && _po_capture(capture, figure, false, pixels);
    dvz_scene_destroy(scene);
    return ok;
}



/**
 * Verify paths, markers, images and triangles keep source order, including alpha 0 and 255.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_mixed_kinds(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    static uint8_t pixels[PO_BYTES];
    DvzColor colors[4] = {
        [PO_TRIANGLES] = {255, 0, 0, 128},
        [PO_IMAGE] = {0, 0, 255, 255},
        [PO_MARKER] = {0, 255, 0, 128},
        [PO_PATH] = {255, 255, 255, 0},
    };
    const PoKind orders[4][4] = {
        {PO_IMAGE, PO_TRIANGLES, PO_MARKER, PO_PATH},
        {PO_PATH, PO_MARKER, PO_TRIANGLES, PO_IMAGE},
        {PO_MARKER, PO_PATH, PO_IMAGE, PO_TRIANGLES},
        {PO_TRIANGLES, PO_IMAGE, PO_PATH, PO_MARKER},
    };
    const char* labels[4] = {"image,tri,marker,path", "path,marker,tri,image",
                             "marker,path,image,tri", "tri,image,path,marker"};
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        // The second pass makes the path fully opaque: alpha 255 must replace.
        if (pass == 1)
            colors[PO_PATH] = (DvzColor){255, 255, 255, 255};
        for (uint32_t o = 0; o < 4; o++)
        {
            PoWork expected = {0};
            for (uint32_t i = 0; i < 4; i++)
                _po_over(false, &expected, colors[orders[o][i]]);
            AT(_po_mixed(&capture, orders[o], colors, pixels));
            char label[96];
            dvz_snprintf(label, sizeof(label), "%s path alpha %u", labels[o], colors[PO_PATH].a);
            AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 33), false, &expected, label));
        }
    }
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Verify z_layer outranks attachment order, equal layers fall back to it, and destroy keeps it.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_z_layer(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    static uint8_t pixels[PO_BYTES];
    const DvzColor a = {255, 0, 0, 255};
    const DvzColor b = {0, 0, 255, 128};
    const int32_t layers[3][2] = {{5, 0}, {0, 0}, {-3, -3}};
    for (uint32_t t = 0; t < 3; t++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = NULL;
        DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE);
        DvzVisual* va =
            _po_rect_visual(scene, PO_IMAGE, -.5f, -.5f, .5f, .5f, a, DVZ_ALPHA_OPAQUE);
        DvzVisual* vb =
            _po_rect_visual(scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, b, DVZ_ALPHA_BLENDED);
        // A is attached first; its z_layer decides whether it still ends up on top.
        AT(_po_attach(panel, va, layers[t][0]));
        AT(_po_attach(panel, vb, layers[t][1]));
        AT(_po_capture(&capture, figure, false, pixels));
        PoWork expected = {0};
        const bool a_on_top = layers[t][0] > layers[t][1];
        _po_over(false, &expected, a_on_top ? b : a);
        _po_over(false, &expected, a_on_top ? a : b);
        AT(_po_match(
            _pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 32), false, &expected,
            a_on_top ? "higher z_layer first" : "equal z_layer insertion"));
        dvz_scene_destroy(scene);
    }

    // Destroying an earlier visual empties it in place (its slot stays, no compaction): the rest
    // keep their order, and a visual attached afterwards lands on top. Detach compaction is
    // covered by test_paint_order_detach_renumbers. Each variant captures a fresh scene once.
    const DvzColor green = {0, 200, 0, 255};
    for (uint32_t reattach = 0; reattach < 2; reattach++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = NULL;
        DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE);
        DvzVisual* first =
            _po_rect_visual(scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, green, DVZ_ALPHA_OPAQUE);
        DvzVisual* vb =
            _po_rect_visual(scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, b, DVZ_ALPHA_BLENDED);
        DvzVisual* va =
            _po_rect_visual(scene, PO_IMAGE, -.5f, -.5f, .5f, .5f, a, DVZ_ALPHA_OPAQUE);
        AT(_po_attach(panel, first, 0));
        AT(_po_attach(panel, vb, 0));
        AT(_po_attach(panel, va, 0));
        dvz_visual_destroy(first);
        if (reattach)
        {
            DvzVisual* last = _po_rect_visual(
                scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, green, DVZ_ALPHA_OPAQUE);
            AT(_po_attach(panel, last, 0));
        }
        AT(_po_capture(&capture, figure, false, pixels));
        PoWork expected = {0}, reversed = {0};
        _po_over(false, &expected, b);
        _po_over(false, &expected, a);
        _po_over(false, &reversed, a);
        _po_over(false, &reversed, b);
        if (reattach)
        {
            expected = (PoWork){0};
            _po_over(false, &expected, green);
        }
        const uint8_t* center = _pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 32);
        AT(_po_match(
            center, false, &expected,
            reattach ? "visual attached after a destroy draws on top"
                     : "order after destroying the first visual"));
        AT(!_po_match(center, false, &reversed, "destroy must not reverse the remaining order"));
        dvz_scene_destroy(scene);
    }
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Verify a translucent joined path and a dashed path keep alpha-once coverage in SOURCE order.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_alpha_once(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    static uint8_t pixels[PO_BYTES];
    const DvzColor red = {255, 0, 0, 128};
    PoWork once = {0}, twice = {0};
    _po_over(false, &once, red);
    _po_over(false, &twice, red);
    _po_over(false, &twice, red);
    AT(_po_distinct(false, &once, false, &twice));

    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE);
    AT(panel != NULL);
    // An L-shaped stroke whose join sits at the panel centre.
    DvzVisual* joined = dvz_path(scene, 0);
    const vec3 lpos[3] = {{-.8f, 0, 0}, {0, 0, 0}, {0, .8f, 0}};
    const DvzColor lcol[3] = {red, red, red};
    const float lwidth[3] = {16, 16, 16};
    AT(dvz_visual_set_data(joined, "position", lpos, 3) == DVZ_OK);
    AT(dvz_visual_set_data(joined, "color", lcol, 3) == DVZ_OK);
    AT(dvz_visual_set_data(joined, "line_width", lwidth, 3) == DVZ_OK);
    AT(dvz_path_set_join(joined, DVZ_PATH_JOIN_MITER, 4.0f) == DVZ_OK);
    AT(dvz_visual_set_alpha_mode(joined, DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(_po_attach(panel, joined, 0));
    AT(_po_capture(&capture, figure, false, pixels));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 31, 31), false, &once, "join (31,31)"));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 31, 32), false, &once, "join (31,32)"));
    dvz_scene_destroy(scene);

    // A dashed horizontal stroke: 16 px on, 16 px off from the left edge, butt caps.
    scene = dvz_scene();
    figure = NULL;
    panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE);
    AT(panel != NULL);
    DvzVisual* dashed = dvz_path(scene, 0);
    const vec3 dpos[2] = {{-1, 0, 0}, {1, 0, 0}};
    const DvzColor dcol[2] = {red, red};
    const float dwidth[2] = {8, 8};
    AT(dvz_visual_set_data(dashed, "position", dpos, 2) == DVZ_OK);
    AT(dvz_visual_set_data(dashed, "color", dcol, 2) == DVZ_OK);
    AT(dvz_visual_set_data(dashed, "line_width", dwidth, 2) == DVZ_OK);
    AT(dvz_path_set_caps(dashed, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
    DvzStrokeDash dash = dvz_stroke_dash();
    dash.count = 2;
    dash.pattern_px[0] = 16;
    dash.pattern_px[1] = 16;
    dash.cap = DVZ_SEGMENT_CAP_BUTT;
    AT(dvz_path_set_dash(dashed, &dash) == DVZ_OK);
    AT(dvz_visual_set_alpha_mode(dashed, DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(_po_attach(panel, dashed, 0));
    AT(_po_capture(&capture, figure, false, pixels));
    PoWork black = {0};
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 8, 31), false, &once, "dash on (8)"));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 40, 31), false, &once, "dash on (40)"));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 24, 31), false, &black, "dash gap (24)"));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 56, 31), false, &black, "dash gap (56)"));
    dvz_scene_destroy(scene);
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Verify per-panel policies with shared visuals, oversized geometry and panel clipping.
 *
 * The left panel is SOURCE and the right panel PHASED; both attach the same two visuals in the
 * same order. Oversized geometry must stay inside each panel: a bleed of the left panel's
 * translucent fill into the right panel would composite it twice there.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_panels_clip(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    static uint8_t pixels[PO_BYTES];
    const DvzColor red = {255, 0, 0, 128};
    const DvzColor green = {0, 200, 0, 255};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* left = _po_panel(scene, &figure, 0, .5f, DVZ_PANEL_PAINT_ORDER_SOURCE);
    DvzPanel* right = _po_panel(scene, &figure, .5f, .5f, DVZ_PANEL_PAINT_ORDER_PHASED);
    AT(left != NULL && right != NULL);
    DvzVisual* fill =
        _po_rect_visual(scene, PO_TRIANGLES, -3, -3, 3, 3, red, DVZ_ALPHA_BLENDED);
    DvzVisual* square =
        _po_rect_visual(scene, PO_IMAGE, -.5f, -.5f, .5f, .5f, green, DVZ_ALPHA_OPAQUE);
    AT(_po_attach(left, fill, 0) && _po_attach(left, square, 0));
    AT(_po_attach(right, fill, 0) && _po_attach(right, square, 0));
    AT(dvz_panel_paint_order(left) == DVZ_PANEL_PAINT_ORDER_SOURCE);
    AT(dvz_panel_paint_order(right) == DVZ_PANEL_PAINT_ORDER_PHASED);
    AT(_po_capture(&capture, figure, false, pixels));
    PoWork green_top = {0}, red_top = {0}, red_once = {0};
    _po_over(false, &green_top, red);
    _po_over(false, &green_top, green);
    _po_over(false, &red_top, green);
    _po_over(false, &red_top, red);
    _po_over(false, &red_once, red);
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 16, 32), false, &green_top, "left centre"));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 48, 32), false, &red_top, "right centre"));
    // Fill-only pixels on both sides of the panel boundary see the fill exactly once.
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 30, 3), false, &red_once, "left edge"));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 33, 3), false, &red_once, "right edge"));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 1, 60), false, &red_once, "left corner"));
    AT(_po_match(_pixel_at(pixels, PO_SIZE, PO_SIZE, 62, 60), false, &red_once, "right corner"));
    dvz_scene_destroy(scene);
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Render two depth-separated opaque triangles in a given order and panel policy.
 *
 * @param capture capture state
 * @param order panel paint order
 * @param red_first whether the red (z = 0.5) rectangle is attached first
 * @param pixels output pixels
 * @return whether the capture succeeded
 */
static bool
_po_depth(PoCapture* capture, DvzPanelPaintOrder order, bool red_first, uint8_t* pixels)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(scene, &figure, 0, 1, order);
    // A perspective camera on +z: the red quad (z = 0.5) is nearer than the blue one.
    DvzCameraDesc camera = dvz_camera_desc();
    camera.view.eye[0] = camera.view.eye[1] = 0.0f;
    camera.view.eye[2] = 4.0f;
    camera.view.target[0] = camera.view.target[1] = camera.view.target[2] = 0.0f;
    camera.view.up[0] = camera.view.up[2] = 0.0f;
    camera.view.up[1] = 1.0f;
    camera.projection.fov_y = 0.66f;
    camera.projection.near_clip = 0.05f;
    camera.projection.far_clip = 100.0f;
    DvzVisual* visuals[2] = {0};
    const float depth[2] = {.5f, -.5f};
    const DvzColor colors[2] = {{255, 0, 0, 255}, {0, 0, 255, 255}};
    bool ok = panel != NULL;
    for (uint32_t i = 0; ok && i < 2; i++)
    {
        visuals[i] = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        const float z = depth[i];
        const vec3 pos[6] = {{-.5f, -.5f, z}, {.5f, -.5f, z}, {.5f, .5f, z},
                             {-.5f, -.5f, z}, {.5f, .5f, z}, {-.5f, .5f, z}};
        const DvzColor c[6] = {colors[i], colors[i], colors[i], colors[i], colors[i], colors[i]};
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        ok = visuals[i] != NULL && dvz_visual_set_data(visuals[i], "position", pos, 6) == DVZ_OK &&
             dvz_visual_set_data(visuals[i], "color", c, 6) == DVZ_OK &&
             dvz_visual_set_material(visuals[i], &material) == DVZ_OK &&
             dvz_visual_set_depth_test(visuals[i], true) == DVZ_OK;
    }
    ok = ok && dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK &&
         dvz_panel_add_visual(panel, visuals[red_first ? 0 : 1], NULL) == DVZ_OK &&
         dvz_panel_add_visual(panel, visuals[red_first ? 1 : 0], NULL) == DVZ_OK &&
         _po_capture(capture, figure, false, pixels);
    dvz_scene_destroy(scene);
    return ok;
}



/**
 * Verify PHASED panels keep depth-tested opaque results while SOURCE panels ignore depth.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_depth_unchanged(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    static uint8_t a[PO_BYTES], b[PO_BYTES];
    // PHASED: the depth test picks the same winner whatever the attachment order.
    AT(_po_depth(&capture, DVZ_PANEL_PAINT_ORDER_PHASED, true, a));
    AT(_po_depth(&capture, DVZ_PANEL_PAINT_ORDER_PHASED, false, b));
    const uint8_t* pa = _pixel_at(a, PO_SIZE, PO_SIZE, 32, 32);
    const uint8_t* pb = _pixel_at(b, PO_SIZE, PO_SIZE, 32, 32);
    log_info("PHASED depth winner RGB=%u,%u,%u / %u,%u,%u", pa[0], pa[1], pa[2], pb[0], pb[1],
             pb[2]);
    AT(memcmp(pa, pb, 3) == 0);
    AT(pa[0] >= 254 && pa[2] <= 1);
    // SOURCE: depth never reorders; the later attachment wins in both orders.
    AT(_po_depth(&capture, DVZ_PANEL_PAINT_ORDER_SOURCE, true, a));
    AT(_po_depth(&capture, DVZ_PANEL_PAINT_ORDER_SOURCE, false, b));
    pa = _pixel_at(a, PO_SIZE, PO_SIZE, 32, 32);
    pb = _pixel_at(b, PO_SIZE, PO_SIZE, 32, 32);
    log_info("SOURCE later winner RGB=%u,%u,%u / %u,%u,%u", pa[0], pa[1], pa[2], pb[0], pb[1],
             pb[2]);
    AT(pa[2] >= 254 && pa[0] <= 1);
    AT(pb[0] >= 254 && pb[2] <= 1);
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Verify an effective long-series envelope path keeps its place in SOURCE order.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_envelope_path(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    static uint8_t pixels[PO_BYTES];
    const DvzColor red = {255, 0, 0, 128};
    const DvzColor white = {255, 255, 255, 255};
    for (uint32_t order = 0; order < 2; order++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = NULL;
        DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE);
        AT(panel != NULL);
        DvzVisual* fill =
            _po_rect_visual(scene, PO_TRIANGLES, -1, -1, 1, 1, red, DVZ_ALPHA_BLENDED);
        DvzVisual* path = dvz_path(scene, 0);
        vec3 position[16] = {0};
        DvzColor color[16] = {0};
        float width[16] = {0};
        for (uint32_t i = 0; i < 16; i++)
        {
            position[i][0] = 8.0f + 3.0f * (float)i;
            position[i][1] = 32.0f;
            color[i] = white;
            width[i] = 6.0f;
        }
        AT(dvz_visual_set_data(path, "position", position, 16) == DVZ_OK);
        AT(dvz_visual_set_data(path, "color", color, 16) == DVZ_OK);
        AT(dvz_visual_set_data(path, "line_width", width, 16) == DVZ_OK);
        AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
        DvzVisualAttachDesc desc = dvz_visual_attach_desc();
        desc.coord_space = DVZ_VISUAL_COORD_PANEL_PIXEL;
        if (order == 0)
            AT(_po_attach(panel, fill, 0));
        AT(dvz_panel_add_visual(panel, path, &desc) == DVZ_OK);
        if (order == 1)
            AT(_po_attach(panel, fill, 0));
        AT(_po_capture(&capture, figure, false, pixels));
        DvzPathLineStatus status = {.struct_size = sizeof(status)};
        AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
        log_info("paint order envelope effective=%d reason=%d", (int)status.effective,
                 (int)status.reason);
        AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
        PoWork expected = {0};
        _po_over(false, &expected, order == 0 ? red : white);
        _po_over(false, &expected, order == 0 ? white : red);
        AT(_po_match(
            _pixel_at(pixels, PO_SIZE, PO_SIZE, 30, 32), false, &expected,
            order == 0 ? "fill then envelope" : "envelope then fill"));
        dvz_scene_destroy(scene);
    }
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Return the brightest pixel of a capture.
 *
 * @param pixels RGBA8 pixels
 * @return pointer to the pixel with the largest RGB sum
 */
static const uint8_t* _po_brightest(const uint8_t* pixels)
{
    const uint8_t* best = pixels;
    for (uint32_t i = 0; i < PO_SIZE * PO_SIZE; i++)
    {
        const uint8_t* p = &pixels[4 * i];
        if (p[0] + p[1] + p[2] > best[0] + best[1] + best[2])
            best = p;
    }
    return best;
}



/**
 * Render a default overlay card with text over an empty panel.
 *
 * @param capture capture state
 * @param before SOURCE order: 0 none (PHASED), 1 set before the first frame, 2 set after it
 * @param pixels output pixels
 * @return whether every capture succeeded
 */
static bool _po_card(PoCapture* capture, uint32_t before, uint8_t* pixels)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(
        scene, &figure, 0, 1, before == 1 ? DVZ_PANEL_PAINT_ORDER_SOURCE : DVZ_PANEL_PAINT_ORDER_PHASED);
    DvzOverlay* overlay = panel != NULL ? dvz_overlay(panel, 0) : NULL;
    DvzOverlayCardDesc desc = dvz_overlay_card_desc();
    desc.text = "MW";
    DvzOverlayCard* card = overlay != NULL ? dvz_overlay_card(overlay, &desc) : NULL;
    DvzOverlayCardStyle style = dvz_overlay_card_style();
    // Large glyphs so stroke cores reach full coverage, and a card wide enough to hold them: the
    // brightest pixel must then lie over the card. Default card and text colors.
    style.text_size_px = 20.0f;
    style.height_px = 30.0f;
    style.glyph_advance_px = 16.0f;
    bool ok = card != NULL && dvz_overlay_card_set_style(card, &style) == DVZ_OK;
    capture->keep_runtime = before == 2;
    ok = ok && _po_capture(capture, figure, false, pixels);
    if (ok && before == 2)
    {
        // The other call order: the glyphs exist before the panel switches to SOURCE.
        ok = dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK &&
             _po_capture(capture, figure, false, pixels);
    }
    capture->keep_runtime = false;
    dvz_scene_destroy(scene);
    if (capture->runtime != NULL)
    {
        dvz_drp2_runtime_destroy(capture->runtime);
        capture->runtime = NULL;
    }
    return ok;
}



/**
 * Verify overlay card text stays above its own card background in a SOURCE panel.
 *
 * Regression for audit F1: SOURCE set before the first text realization left the glyph
 * attachment in the paint pass, under the overlay-phase card background.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_overlay_card_text(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    static uint8_t pixels[PO_BYTES];
    const DvzColor card_bg = {16, 22, 32, 225};
    const DvzColor text = {245, 248, 255, 255};
    PoWork text_on_top = {0}, card_on_top = {0};
    _po_over(false, &text_on_top, card_bg);
    _po_over(false, &text_on_top, text);
    // Negative control: the misrouted order draws the text first, then the card over it.
    _po_over(false, &card_on_top, text);
    _po_over(false, &card_on_top, card_bg);
    AT(_po_distinct(false, &text_on_top, false, &card_on_top));

    const char* labels[3] = {"PHASED control", "SOURCE before first frame", "SOURCE after"};
    uint8_t brightest[3][3] = {{0}};
    for (uint32_t before = 0; before < 3; before++)
    {
        AT(_po_card(&capture, before, pixels));
        const uint8_t* p = _po_brightest(pixels);
        dvz_memcpy(brightest[before], 3, p, 3);
        log_info(
            "paint order card text %s: brightest RGB=%u,%u,%u", labels[before], p[0], p[1], p[2]);
        AT(_po_match(p, false, &text_on_top, labels[before]));
        AT(!_po_match(p, false, &card_on_top, "card background over its own text"));
    }
    for (uint32_t c = 0; c < 3; c++)
        AT(abs((int)brightest[1][c] - (int)brightest[0][c]) <= PO_TOL &&
           abs((int)brightest[2][c] - (int)brightest[0][c]) <= PO_TOL);
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Build the F2 scene: detached chrome before a polygon composite, then a later rectangle.
 *
 * @param capture capture state
 * @param with_card whether an overlay card is realized and destroyed too (more detaches)
 * @param pixels output pixels
 * @param out_last whether the rectangle sorts after both composite children
 * @return whether every capture succeeded
 */
static bool _po_detach_scene(PoCapture* capture, bool with_card, uint8_t* pixels, bool* out_last)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_SOURCE);
    bool ok = panel != NULL &&
              dvz_panel_set_background_color(panel, (DvzColor){40, 40, 40, 255}) == DVZ_OK;
    DvzPanelBorderDesc border = dvz_panel_border_desc();
    ok = ok && dvz_panel_set_border(panel, &border) == DVZ_OK;
    DvzOverlayCard* card = NULL;
    capture->keep_runtime = with_card;
    if (ok && with_card)
    {
        DvzOverlay* overlay = dvz_overlay(panel, 0);
        DvzOverlayCardDesc desc = dvz_overlay_card_desc();
        desc.text = "x";
        card = overlay != NULL ? dvz_overlay_card(overlay, &desc) : NULL;
        // One frame realizes the card's background and text attachments before the composite.
        ok = card != NULL && _po_capture(capture, figure, false, pixels);
    }
    const dvec2 xy[4] = {{-.5, -.5}, {.5, -.5}, {.5, .5}, {-.5, .5}};
    DvzPolygon* polygon = ok ? dvz_polygon(scene, 0) : NULL;
    ok = polygon != NULL &&
         dvz_polygon_set_geometry(
             polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                        .outer = {.xy = xy, .count = 4}}) == DVZ_OK &&
         dvz_polygon_set_fill_color(polygon, (DvzColor){0, 0, 255, 255}) == DVZ_OK &&
         dvz_polygon_set_stroke_color(polygon, (DvzColor){0, 255, 0, 255}) == DVZ_OK &&
         dvz_polygon_set_stroke_width_px(polygon, 8.0f) == DVZ_OK;
    DvzComposite* composite = ok ? dvz_polygon_composite(polygon, 0) : NULL;
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.coord_space = DVZ_VISUAL_COORD_VIEW;
    attach.controller_mode = DVZ_CONTROLLER_FIXED;
    ok = composite != NULL && dvz_panel_add_composite(panel, composite, &attach) == DVZ_OK;
    // Each clear removes one slot in front of the composite and compacts the panel.
    ok = ok && dvz_panel_clear_background(panel) == DVZ_OK &&
         dvz_panel_clear_border(panel) == DVZ_OK;
    if (ok && card != NULL)
        dvz_overlay_card_destroy(card);
    DvzVisual* rect = ok ? _po_rect_visual(
                               scene, PO_TRIANGLES, -.8f, -.8f, .8f, .8f, (DvzColor){255, 0, 0, 255},
                               DVZ_ALPHA_OPAQUE)
                         : NULL;
    ok = ok && _po_attach(panel, rect, 0);
    if (ok)
    {
        // The rectangle must sort after every composite child (overlay chrome may follow it).
        uint32_t order[DVZ_SCENE_MAX_VISUALS] = {0};
        _scene_panel_visual_order(panel, order);
        uint32_t rect_pos = 0, child_pos = 0, children = 0;
        for (uint32_t oi = 0; oi < panel->visual_count; oi++)
        {
            const DvzPanelAttach* slot = &panel->visuals[order[oi]];
            if (slot->visual == rect)
                rect_pos = oi;
            if (slot->has_parent_order)
            {
                child_pos = oi;
                children++;
            }
        }
        *out_last = children == 2 && rect_pos > child_pos;
    }
    ok = ok && _po_capture(capture, figure, false, pixels);
    capture->keep_runtime = false;
    dvz_scene_destroy(scene);
    if (capture->runtime != NULL)
    {
        dvz_drp2_runtime_destroy(capture->runtime);
        capture->runtime = NULL;
    }
    return ok;
}



/**
 * Verify a visual attached after a polygon composite stays on top after chrome detaches.
 *
 * Regression for audit F2: detaches renumbered insertion indexes but not the composite's parent
 * index, so a later rectangle tied with the composite (two detaches: the stroke drew over it) or
 * sorted below it (more detaches: the fill drew over it).
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_detach_renumbers(TstContext* suite, const TstCase* item)
{
    (void)item;
    PoCapture capture = {.ctx = _po_gpu(suite)};
    if (capture.ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    static uint8_t pixels[PO_BYTES];
    PoWork red = {0}, green = {0}, blue = {0};
    _po_over(false, &red, (DvzColor){255, 0, 0, 255});
    _po_over(false, &green, (DvzColor){0, 255, 0, 255});
    _po_over(false, &blue, (DvzColor){0, 0, 255, 255});
    for (uint32_t with_card = 0; with_card < 2; with_card++)
    {
        bool last = false;
        AT(_po_detach_scene(&capture, with_card == 1, pixels, &last));
        AT(last);
        const uint8_t* center = _pixel_at(pixels, PO_SIZE, PO_SIZE, 32, 32);
        // The polygon edge sits at x=16 with an 8 px stroke.
        const uint8_t* stroke = _pixel_at(pixels, PO_SIZE, PO_SIZE, 16, 32);
        AT(_po_match(center, false, &red, "rectangle over the polygon fill"));
        AT(!_po_match(center, false, &blue, "polygon fill over a later rectangle"));
        AT(_po_match(stroke, false, &red, "rectangle over the polygon stroke"));
        AT(!_po_match(stroke, false, &green, "polygon stroke over a later rectangle"));
    }
    _po_capture_destroy(&capture);
    return 0;
}



/**
 * Run one runtime ITEM query at the panel centre.
 *
 * @param runtime GPU runtime
 * @param figure figure
 * @param panel panel
 * @param id request id
 * @param out result
 * @return whether the query was processed and polled
 */
static bool
_po_query(DvzDrp2Runtime* runtime, DvzFigure* figure, DvzPanel* panel, uint64_t id, DvzQueryResult* out)
{
    DvzQueryRequest request = dvz_query_request();
    request.request_id = id;
    request.target = DVZ_SCENE_TARGET_ITEM;
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    return dvz_panel_query_px(panel, PO_SIZE / 2, PO_SIZE / 2, &request) == DVZ_OK &&
           dvz_figure_process_queries(figure, runtime, &caps) == 1 &&
           dvz_scene_poll_query(dvz_figure_scene(figure), out);
}



/**
 * Run real GPU item queries in SOURCE panels with PHASED controls.
 *
 * A single participant answers as a hit naming it. Two overlapping opaque markers at equal depth
 * answer with the last painted one, for both attachment orders and when z_layer reverses the
 * attachment order. This covers flat opaque markers only: the identity pass arbitrates on GPU
 * depth, so content whose depth disagrees with paint order is not covered.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_query_runtime(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzGpuCtx* ctx = _po_gpu(suite);
    if (ctx == NULL)
    {
        tst_skip(suite, "Vulkan rendering unavailable");
        return 0;
    }
    DvzDrp2RuntimeConfig config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    for (uint32_t c = 0; c < 4; c++)
    {
        // 0: one marker; 1: red then blue; 2: blue then red; 3: red then blue, but blue has a
        // lower z_layer so red paints last. Each case also runs in a PHASED control panel.
        for (uint32_t order = 0; order < 2; order++)
        {
            DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&config);
            ANN(runtime);
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = NULL;
            DvzPanel* panel = _po_panel(
                scene, &figure, 0, 1,
                order == 0 ? DVZ_PANEL_PAINT_ORDER_SOURCE : DVZ_PANEL_PAINT_ORDER_PHASED);
            DvzVisual* red = _po_rect_visual(
                scene, PO_MARKER, -.5f, -.5f, .5f, .5f, (DvzColor){255, 0, 0, 255},
                DVZ_ALPHA_OPAQUE);
            DvzVisual* blue = _po_rect_visual(
                scene, PO_MARKER, -.5f, -.5f, .5f, .5f, (DvzColor){0, 0, 255, 255},
                DVZ_ALPHA_OPAQUE);
            dvz_visual_set_query_capabilities(red, DVZ_QUERY_CAPABILITY_ITEM);
            dvz_visual_set_query_capabilities(blue, DVZ_QUERY_CAPABILITY_ITEM);
            DvzVisualAttachDesc attach = dvz_visual_attach_desc();
            attach.coord_space = DVZ_VISUAL_COORD_VIEW;
            DvzVisual* first = c == 2 ? blue : red;
            DvzVisual* second = c == 2 ? red : blue;
            AT(dvz_panel_add_visual(panel, first, &attach) == DVZ_OK);
            DvzVisualAttachDesc second_attach = attach;
            second_attach.z_layer = c == 3 ? -1 : 0;
            if (c > 0)
                AT(dvz_panel_add_visual(panel, second, &second_attach) == DVZ_OK);
            DvzQueryResult result = {0};
            AT(_po_query(runtime, figure, panel, 950 + 2 * c + order, &result));
            DvzVisual* painted_last = c == 0 || c == 3 ? first : second;
            const DvzId top = _scene_visual_public_id(scene, painted_last);
            const DvzId bottom =
                _scene_visual_public_id(scene, painted_last == first ? second : first);
            log_info(
                "paint order runtime query %s case %u: status=%d hit=%d visual=%s",
                order == 0 ? "SOURCE" : "PHASED", c, (int)result.status, (int)result.hit,
                result.visual_id == top      ? "top (last painted)"
                : result.visual_id == bottom ? "bottom"
                                             : "other");
            AT(result.status == DVZ_QUERY_STATUS_HIT && result.hit);
            // Opaque flat markers at equal depth: the hit names the last painted visual.
            AT(result.visual_id == top);
            AT(result.visual_id != bottom || c == 0);
            dvz_scene_destroy(scene);
            dvz_drp2_runtime_destroy(runtime);
        }
    }
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}
#endif



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * Return whether a generated role keeps its documented phase outside SOURCE ordering.
 *
 * @param role generated role
 * @return whether the role draws in the overlay phase
 */
static bool _po_overlay_role(DvzGeneratedVisualRole role)
{
    switch (role)
    {
    case DVZ_GENERATED_VISUAL_PANEL_BACKGROUND:
    case DVZ_GENERATED_VISUAL_AXIS_GRID:
    case DVZ_GENERATED_VISUAL_DATA_DEFAULT:
    case DVZ_GENERATED_VISUAL_GUIDE_LINE:
    case DVZ_GENERATED_VISUAL_GUIDE_FILL:
    case DVZ_GENERATED_VISUAL_GUIDE_OUTLINE:
        return false;
    default:
        return true;
    }
}



/**
 * Verify generated text, legends and cards keep their overlay phase in either call order.
 *
 * Regression for audit F1: participation must follow the generated role assigned when text
 * glyphs are realized, including when SOURCE was set before the first frame.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_generated_roles(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t after = 0; after < 2; after++)
    {
        DvzScene* scene = dvz_scene();
        // Large enough for a deterministic legend layout.
        DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
        DvzPanel* panel = _po_panel(
            scene, &figure, 0, 1,
            after ? DVZ_PANEL_PAINT_ORDER_PHASED : DVZ_PANEL_PAINT_ORDER_SOURCE);
        AT(panel != NULL);
        AT(dvz_panel_set_axes_2d(panel, NULL) == DVZ_OK);
        DvzScale* scale = dvz_scale(
            scene, &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc),
                                   .kind = DVZ_SCALE_CATEGORICAL});
        DvzScaleCategory categories[1] = {
            {.category_id = 1, .order = 0, .label = "One", .color = {255, 0, 0, 255}}};
        AT(dvz_scale_set_categories(scale, categories, 1) == DVZ_OK);
        AT(dvz_legend(panel, scale, NULL) != NULL);
        DvzOverlayCardDesc desc = dvz_overlay_card_desc();
        desc.text = "card";
        AT(dvz_overlay_card(dvz_overlay(panel, 0), &desc) != NULL);
        DvzVisual* data = _po_rect_visual(
            scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, (DvzColor){0, 0, 255, 128},
            DVZ_ALPHA_BLENDED);
        AT(_po_attach(panel, data, 0));

        DvzDiagnosticReport report = {0};
        dvz_diagnostic_report_init(&report);
        AT(_po_emits(figure, &report));
        if (after)
        {
            AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
            dvz_diagnostic_report_init(&report);
            AT(_po_emits(figure, &report));
        }

        uint32_t text_roles = 0, overlay_checked = 0;
        for (uint32_t i = 0; i < panel->visual_count; i++)
        {
            const DvzPanelAttach* attach = &panel->visuals[i];
            if (attach->visual == NULL)
                continue;
            // The cached participation must equal a fresh resolution for every attachment.
            AT(attach->source_paint == _scene_panel_attach_joins_source_order(panel, attach));
            if (!attach->has_generated_role)
            {
                AT(attach->source_paint);
                continue;
            }
            const DvzGeneratedVisualRole role = attach->generated_role;
            if (role == DVZ_GENERATED_VISUAL_AXIS_TEXT || role == DVZ_GENERATED_VISUAL_LEGEND_TEXT ||
                role == DVZ_GENERATED_VISUAL_OVERLAY_TEXT)
                text_roles++;
            if (!_po_overlay_role(role))
                continue;
            AT(!attach->source_paint);
            DvzSceneVisualPassCaps caps = {0};
            if (_scene_visual_pass_caps_from_visual(attach->visual, attach, &caps))
            {
                AT(caps.layer == DVZ_SCENE_VISUAL_LAYER_OVERLAY);
                overlay_checked++;
            }
        }
        log_info(
            "paint order generated roles (%s first frame): %u text attachments, %u overlay "
            "pass caps checked",
            after ? "SOURCE after" : "SOURCE before", text_roles, overlay_checked);
        // Axis, legend and card text each realize a text visual and a glyph visual.
        AT(text_roles >= 6);
        AT(overlay_checked >= text_roles);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Verify the public policy API, attachment resolution and generated-role boundaries.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_policy(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_PHASED);
    AT(panel != NULL);
    AT(dvz_panel_paint_order(panel) == DVZ_PANEL_PAINT_ORDER_PHASED);
    AT(dvz_panel_paint_order(NULL) == DVZ_PANEL_PAINT_ORDER_PHASED);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_set_paint_order(panel, (DvzPanelPaintOrder)7) != DVZ_OK);
    AT(dvz_panel_set_paint_order(NULL, DVZ_PANEL_PAINT_ORDER_SOURCE) != DVZ_OK);
    AT(dvz_panel_paint_order(panel) == DVZ_PANEL_PAINT_ORDER_PHASED);

    DvzVisual* data = _po_rect_visual(
        scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, (DvzColor){255, 0, 0, 255}, DVZ_ALPHA_OPAQUE);
    DvzVisual* guide = _po_rect_visual(
        scene, PO_PATH, -.5f, -.1f, .5f, .1f, (DvzColor){0, 0, 0, 255}, DVZ_ALPHA_OPAQUE);
    DvzVisual* grid = _po_rect_visual(
        scene, PO_PATH, -.5f, -.1f, .5f, .1f, (DvzColor){0, 0, 0, 255}, DVZ_ALPHA_OPAQUE);
    DvzVisual* ticks = _po_rect_visual(
        scene, PO_PATH, -.5f, -.1f, .5f, .1f, (DvzColor){0, 0, 0, 255}, DVZ_ALPHA_OPAQUE);
    AT(_po_attach(panel, data, 0));
    AT(_scene_panel_add_generated_visual(panel, guide, DVZ_GENERATED_VISUAL_GUIDE_LINE, 0) == 0);
    AT(_scene_panel_add_generated_visual(panel, grid, DVZ_GENERATED_VISUAL_AXIS_GRID, 0) == 0);
    AT(_scene_panel_add_generated_visual(panel, ticks, DVZ_GENERATED_VISUAL_AXIS_MARKS, 0) == 0);
    for (uint32_t i = 0; i < panel->visual_count; i++)
        AT(!panel->visuals[i].source_paint);

    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
    AT(panel->visuals[0].source_paint);  // plain data attachment
    AT(panel->visuals[1].source_paint);  // annotation guide line keeps its authored z_layer
    AT(!panel->visuals[2].source_paint); // grid stays below the ordered pass
    AT(!panel->visuals[3].source_paint); // axis marks stay in the overlay phase
    // Attachments added after the policy resolve immediately; the visual is never mutated.
    DvzVisual* late = _po_rect_visual(
        scene, PO_MARKER, -.5f, -.5f, .5f, .5f, (DvzColor){0, 0, 255, 255}, DVZ_ALPHA_OPAQUE);
    AT(_po_attach(panel, late, 0));
    AT(panel->visuals[4].source_paint);
    AT(!data->paint && !late->paint);

    DvzSceneVisualPassCaps caps = {0};
    AT(_scene_visual_pass_caps_from_visual(data, &panel->visuals[0], &caps));
    AT(caps.layer == DVZ_SCENE_VISUAL_LAYER_PAINT);
    AT(caps.draws_in_transparent_blend_pass && !caps.draws_in_opaque_pass);
    AT(!caps.writes_depth && !caps.can_depth_test && !caps.needs_depth_attachment);
    AT(_scene_visual_pass_caps_from_visual(grid, &panel->visuals[2], &caps));
    AT(caps.layer != DVZ_SCENE_VISUAL_LAYER_PAINT);
    AT(_scene_visual_pass_caps_from_visual(ticks, &panel->visuals[3], &caps));
    AT(caps.layer == DVZ_SCENE_VISUAL_LAYER_OVERLAY);
    DvzSceneDrawContract contract = {0};
    AT(_scene_draw_contract_from_visual(
        data, &panel->visuals[0], DVZ_FRAME_PLAN_RENDER_PASS_TRANSPARENT_BLEND, &contract));
    AT((contract.depth_policy & (DVZ_SCENE_DEPTH_POLICY_TEST | DVZ_SCENE_DEPTH_POLICY_WRITE)) == 0);

    // Back to PHASED: the same attachments return to their alpha-mode phases.
    AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_PHASED) == DVZ_OK);
    for (uint32_t i = 0; i < panel->visual_count; i++)
        AT(!panel->visuals[i].source_paint);
    AT(_scene_visual_pass_caps_from_visual(data, &panel->visuals[0], &caps));
    AT(caps.layer != DVZ_SCENE_VISUAL_LAYER_PAINT && caps.draws_in_opaque_pass);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Verify ineligible participants fail emission with a diagnostic naming the panel policy.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_rejects_ineligible(TstContext* suite, const TstCase* item)
{
    (void)item;
    for (uint32_t c = 0; c < 4; c++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = NULL;
        DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_PHASED);
        AT(panel != NULL);
        DvzVisual* visual = NULL;
        const char* reason = NULL;
        if (c == 0)
        {
            visual = _po_rect_visual(
                scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, (DvzColor){255, 0, 0, 128},
                DVZ_ALPHA_WBOIT);
            reason = "mask and OIT";
        }
        else if (c == 1)
        {
            visual = _po_rect_visual(
                scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, (DvzColor){255, 0, 0, 128},
                DVZ_ALPHA_BLENDED);
            AT(dvz_visual_set_blend_mode(visual, DVZ_BLEND_ADDITIVE) == DVZ_OK);
            reason = "source-over";
        }
        else if (c == 2)
        {
            visual = dvz_mesh(scene, 0);
            const vec3 pos[3] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {0, .5f, 0}};
            AT(dvz_visual_set_data(visual, "position", pos, 3) == DVZ_OK);
            reason = "unlit material";
        }
        else
        {
            visual = _po_rect_visual(
                scene, PO_TRIANGLES, -.5f, -.5f, .5f, .5f, (DvzColor){255, 0, 0, 255},
                DVZ_ALPHA_MASK);
            reason = "mask and OIT";
        }
        AT(visual != NULL);
        AT(_po_attach(panel, visual, 0));
        // The same attachment is valid in PHASED order.
        DvzDiagnosticReport report = {0};
        dvz_diagnostic_report_init(&report);
        if (c != 3)
            AT(_po_emits(figure, &report));
        AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
        dvz_diagnostic_report_init(&report);
        AT(!_po_emits(figure, &report));
        AT(_po_report_contains(&report, "SOURCE paint order"));
        AT(_po_report_contains(&report, reason));
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Verify SOURCE participants take the same query route as in a PHASED panel.
 *
 * Routing only: without a runtime both requests end with the same GPU execution status. Visual-
 * level paint makes the whole panel report unsupported composition; the panel policy must not.
 * Real hits are covered by test_paint_order_query_runtime.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_queries_unchanged(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = NULL;
    DvzPanel* panel = _po_panel(scene, &figure, 0, 1, DVZ_PANEL_PAINT_ORDER_PHASED);
    AT(panel != NULL);
    DvzVisual* point = dvz_point(scene, 0);
    const vec3 position[1] = {{0, 0, 0}};
    AT(dvz_visual_set_data(point, "position", position, 1) == DVZ_OK);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_panel_add_visual(panel, point, NULL) == DVZ_OK);
    DvzQueryResult results[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
    {
        // 0: PHASED, 1: SOURCE, 2: SOURCE with the visual itself flagged as paint.
        if (i == 1)
            AT(dvz_panel_set_paint_order(panel, DVZ_PANEL_PAINT_ORDER_SOURCE) == DVZ_OK);
        if (i == 2)
            AT(dvz_visual_set_paint(point, true) == DVZ_OK);
        DvzQueryRequest request = dvz_query_request();
        request.request_id = 900 + i;
        request.target = DVZ_SCENE_TARGET_ITEM;
        AT(dvz_panel_query_px(panel, 32, 32, &request) == DVZ_OK);
        AT(dvz_figure_process_queries(figure, NULL, NULL) == 1);
        AT(dvz_scene_poll_query(scene, &results[i]));
        log_info("paint order query %u status=%d", i, (int)results[i].status);
    }
    AT(results[1].status == results[0].status);
    AT(results[1].visual_id == results[0].visual_id);
    // Control: visual-level paint still triggers the panel-wide unsupported diagnostic.
    AT(results[2].status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(results[0].status != DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

/* The WGSL export reuses the scene builders above, which share the vklite guard. */
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
/**
 * Emit SOURCE scenes and a PHASED control as WebGPU streams with browser pixel expectations.
 *
 * The CPU case checks that WGSL emission accepts the SOURCE order. When the environment variable
 * DVZ_PAINT_ORDER_WGSL_DIR names a directory, it also writes each stream and an
 * expectations.jsonl file there for tools/webgpu_paint_order_check.mjs to replay in a browser.
 *
 * @param suite active test context
 * @param item active test case
 * @return zero on success
 */
static int test_paint_order_wgsl_streams(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    PoCapture capture = {.wgsl = true, .export_dir = getenv("DVZ_PAINT_ORDER_WGSL_DIR")};
    if (capture.export_dir != NULL && capture.export_dir[0] == '\0')
        capture.export_dir = NULL;
    if (capture.export_dir != NULL)
    {
        char path[512];
        dvz_snprintf(path, sizeof(path), "%s/expectations.jsonl", capture.export_dir);
        capture.manifest = fopen(path, "wb");
        AT(capture.manifest != NULL);
    }
    const char* modes[2] = {"linear", "legacy"};
    const DvzColor red = {255, 0, 0, 153};
    const DvzColor blue = {0, 64, 255, 102};
    const DvzColor fill = {255, 0, 0, 128};
    const DvzColor line = {0, 200, 0, 255};
    for (uint32_t mode = 0; mode < 2; mode++)
    {
        const bool legacy = mode == 1;
        PoWork rb = {0}, br = {0}, line_on_top = {0}, fill_on_top = {0};
        _po_over(legacy, &rb, red);
        _po_over(legacy, &rb, blue);
        _po_over(legacy, &br, blue);
        _po_over(legacy, &br, red);
        _po_over(legacy, &line_on_top, fill);
        _po_over(legacy, &line_on_top, line);
        _po_over(legacy, &fill_on_top, line);
        _po_over(legacy, &fill_on_top, fill);

        dvz_snprintf(capture.name, sizeof(capture.name), "po_red_blue_%s", modes[mode]);
        AT(_po_two_translucent(&capture, true, legacy, NULL));
        _po_expect(&capture, legacy, 32, 32, &rb, &br, "SOURCE red then blue");
        dvz_snprintf(capture.name, sizeof(capture.name), "po_blue_red_%s", modes[mode]);
        AT(_po_two_translucent(&capture, false, legacy, NULL));
        _po_expect(&capture, legacy, 32, 32, &br, &rb, "SOURCE blue then red");

        dvz_snprintf(capture.name, sizeof(capture.name), "po_fill_line_%s", modes[mode]);
        AT(_po_opaque_translucent(&capture, DVZ_PANEL_PAINT_ORDER_SOURCE, true, legacy, NULL));
        _po_expect(&capture, legacy, 32, 33, &line_on_top, &fill_on_top, "SOURCE fill then opaque line");
        dvz_snprintf(capture.name, sizeof(capture.name), "po_line_fill_%s", modes[mode]);
        AT(_po_opaque_translucent(&capture, DVZ_PANEL_PAINT_ORDER_SOURCE, false, legacy, NULL));
        _po_expect(&capture, legacy, 32, 33, &fill_on_top, &line_on_top, "SOURCE opaque line then fill");
        dvz_snprintf(capture.name, sizeof(capture.name), "po_phased_fill_line_%s", modes[mode]);
        AT(_po_opaque_translucent(&capture, DVZ_PANEL_PAINT_ORDER_PHASED, true, legacy, NULL));
        _po_expect(&capture, legacy, 32, 33, &fill_on_top, &line_on_top, "PHASED control fill then line");
    }

    DvzColor colors[4] = {
        [PO_TRIANGLES] = {255, 0, 0, 128},
        [PO_IMAGE] = {0, 0, 255, 255},
        [PO_MARKER] = {0, 255, 0, 128},
        [PO_PATH] = {255, 255, 255, 0},
    };
    const PoKind orders[2][4] = {
        {PO_IMAGE, PO_TRIANGLES, PO_MARKER, PO_PATH},
        {PO_PATH, PO_MARKER, PO_TRIANGLES, PO_IMAGE},
    };
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        if (pass == 1)
            colors[PO_PATH] = (DvzColor){255, 255, 255, 255};
        for (uint32_t o = 0; o < 2; o++)
        {
            PoWork expected = {0};
            for (uint32_t i = 0; i < 4; i++)
                _po_over(false, &expected, colors[orders[o][i]]);
            dvz_snprintf(capture.name, sizeof(capture.name), "po_mixed_%u_alpha%u", o,
                         colors[PO_PATH].a);
            AT(_po_mixed(&capture, orders[o], colors, NULL));
            _po_expect(&capture, false, 32, 33, &expected, NULL, "SOURCE mixed kinds");
        }
    }
    // Audit F1: overlay card text set up before the first frame, with a PHASED control.
    {
        const DvzColor card_bg = {16, 22, 32, 225};
        const DvzColor text = {245, 248, 255, 255};
        PoWork text_on_top = {0}, card_on_top = {0};
        _po_over(false, &text_on_top, card_bg);
        _po_over(false, &text_on_top, text);
        _po_over(false, &card_on_top, text);
        _po_over(false, &card_on_top, card_bg);
        dvz_snprintf(capture.name, sizeof(capture.name), "po_card_text_source");
        AT(_po_card(&capture, 1, NULL));
        _po_expect(
            &capture, false, UINT32_MAX, 0, &text_on_top, &card_on_top,
            "SOURCE card text above its background");
        dvz_snprintf(capture.name, sizeof(capture.name), "po_card_text_phased");
        AT(_po_card(&capture, 0, NULL));
        _po_expect(
            &capture, false, UINT32_MAX, 0, &text_on_top, &card_on_top,
            "PHASED control card text");
    }
    // Audit F2: a rectangle attached after a composite and two chrome detaches stays on top.
    {
        PoWork rect = {0}, stroke = {0}, fill_work = {0};
        _po_over(false, &rect, (DvzColor){255, 0, 0, 255});
        _po_over(false, &stroke, (DvzColor){0, 255, 0, 255});
        _po_over(false, &fill_work, (DvzColor){0, 0, 255, 255});
        bool last = false;
        dvz_snprintf(capture.name, sizeof(capture.name), "po_detach_composite");
        AT(_po_detach_scene(&capture, false, NULL, &last));
        AT(last);
        _po_expect(&capture, false, 32, 32, &rect, &fill_work, "rectangle over composite fill");
        _po_expect(&capture, false, 16, 32, &rect, &stroke, "rectangle over composite stroke");
    }
    if (capture.manifest != NULL)
        fclose(capture.manifest);
    return 0;
}
#endif



/**
 * Register panel paint-order tests.
 *
 * @param suite suite receiving the tests
 * @return zero on success
 */
int test_scene_paint_order(TstSuite* suite)
{
    TST_MODULE(suite, "scene");
    TST_GROUP("paint-order");
    const char* tags = "scene";
    TST_CASE(test_paint_order_policy);
    TST_CASE(test_paint_order_rejects_ineligible);
    TST_CASE(test_paint_order_queries_unchanged);
    TST_CASE(test_paint_order_generated_roles);
#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
    TST_CASE(test_paint_order_wgsl_streams);
    TstFunction tests[] = {
        test_paint_order_translucent_reverses, test_paint_order_opaque_after_translucent,
        test_paint_order_mixed_kinds,          test_paint_order_z_layer,
        test_paint_order_alpha_once,           test_paint_order_panels_clip,
        test_paint_order_depth_unchanged,      test_paint_order_envelope_path,
        test_paint_order_overlay_card_text,    test_paint_order_detach_renumbers,
        test_paint_order_query_runtime,
    };
    const char* names[] = {
        "test_paint_order_translucent_reverses", "test_paint_order_opaque_after_translucent",
        "test_paint_order_mixed_kinds",          "test_paint_order_z_layer",
        "test_paint_order_alpha_once",           "test_paint_order_panels_clip",
        "test_paint_order_depth_unchanged",      "test_paint_order_envelope_path",
        "test_paint_order_overlay_card_text",    "test_paint_order_detach_renumbers",
        "test_paint_order_query_runtime",
    };
    for (uint32_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
    {
        TstCaseDesc desc = tst_case_desc(names[i], names[i], tests[i]);
        desc.tags = "scene";
        desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;
        desc.isolation = TST_ISOLATION_PROCESS;
        desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
        tst_suite_add_case(suite, desc);
    }
#endif
    return 0;
}
