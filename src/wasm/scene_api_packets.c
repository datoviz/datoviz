/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WASM scene bridge packet export and diagnostics                                              */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "scene_api_internal.h"
#include "text/text_internal.h"



/**
 * Select transparent output before creating figures or recording frames.
 *
 * @param scene_handle scene handle
 * @param enabled zero for opaque, one for transparent
 * @return zero on success, otherwise a diagnostic error
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_set_transparent_output(uint32_t scene_handle, uint32_t enabled)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL)
        return -1;
    if (enabled > 1)
        return _fail(scene, "transparent output flag must be 0 or 1");
    if (scene->resource_version != 0 || scene->frame_index != 0 || scene->scenario_figure != NULL)
        return _fail(scene, "transparent output must be selected before frame recording");
    _clear_payload(scene);
    scene->transparent_output = enabled != 0;
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_set_canvas_format(uint32_t scene_handle, uint32_t color_format)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL)
        return -1;
    if (
        color_format != DVZ_FORMAT_R8G8B8A8_UNORM &&
        color_format != DVZ_FORMAT_B8G8R8A8_UNORM &&
        color_format != DVZ_FORMAT_R16G16B16A16_SFLOAT)
        return _fail(scene, "unsupported WASM canvas format");
    _clear_payload(scene);
    scene->color_format = color_format;
    return 0;
}



/**
 * Select the color pipeline of one figure, as `dvz_figure_set_color_pipeline()` does natively.
 *
 * @param scene_handle scene handle
 * @param figure_handle figure handle owned by the scene
 * @param pipeline zero for linear sRGB, one for legacy sRGB blending
 * @return zero on success, otherwise a diagnostic error
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_figure_set_color_pipeline(
    uint32_t scene_handle, uint32_t figure_handle, uint32_t pipeline)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    DvzWasmApiFigure* figure = _figure(figure_handle);
    if (scene == NULL)
        return -1;
    if (figure == NULL || figure->owner != scene || figure->figure == NULL)
        return _fail(scene, "invalid WASM figure for color pipeline");
    if (pipeline != DVZ_COLOR_PIPELINE_LINEAR_SRGB &&
        pipeline != DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND)
        return _fail(scene, "unsupported WASM color pipeline");
    if (dvz_figure_set_color_pipeline(figure->figure, (DvzColorPipeline)pipeline) != DVZ_OK)
        return _fail(scene, "figure rejected color pipeline");
    _clear_payload(scene);
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_set_capabilities(
    uint32_t scene_handle, uint32_t max_texture_dimension_2d, uint32_t max_bind_groups,
    uint32_t max_vertex_buffers, uint32_t max_buffer_size,
    uint32_t min_texture_copy_bytes_per_row_alignment, uint32_t max_sample_count,
    uint32_t supports_color_blending, uint32_t max_color_attachments,
    uint32_t supports_float_render_targets)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL)
        return -1;
    if (max_texture_dimension_2d == 0 || max_bind_groups == 0 || max_vertex_buffers == 0 ||
        max_buffer_size == 0 || min_texture_copy_bytes_per_row_alignment == 0 ||
        max_sample_count == 0 || max_color_attachments == 0)
    {
        return _fail(scene, "invalid WASM capability snapshot");
    }
    _clear_payload(scene);
    scene->caps.max_texture_dimension_2d = max_texture_dimension_2d;
    scene->caps.max_bind_groups = max_bind_groups;
    scene->caps.max_vertex_buffers = max_vertex_buffers;
    scene->caps.max_buffer_size = max_buffer_size;
    scene->caps.max_color_sample_count = max_sample_count;
    scene->caps.max_depth_sample_count = max_sample_count;
    scene->caps.min_texture_copy_bytes_per_row_alignment =
        min_texture_copy_bytes_per_row_alignment;
    scene->caps.supports_color_blending = supports_color_blending != 0;
    scene->caps.max_color_attachments = max_color_attachments;
    scene->caps.render_target_format_rgba16float = supports_float_render_targets != 0;
    scene->caps.render_target_format_r16float = supports_float_render_targets != 0;
    scene->caps.supports_render_target_sampling = supports_float_render_targets != 0;
    return 0;
}



/**
 * Return the text atlas producers compiled into this module.
 *
 * Bit 0 is STB SDF, bit 1 the embedded printable-ASCII MSDF products, bit 2 runtime MSDF
 * generation, and bit 3 FreeType bitmaps. Requests outside these producers use an STB SDF atlas,
 * which `dvz_wasm_api_text_atlases()` reports as the realized backend.
 *
 * @return a mask of text atlas feature bits
 */
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_text_features(void) { return _scene_text_atlas_features(); }



/**
 * Report every realized font atlas of one scene.
 *
 * Each entry has five words: font source id, requested backend, realized backend, em size in
 * thousandths of a pixel, and glyph count. A requested MSDF atlas realized as STB SDF is an SDF
 * adaptation, never MSDF output.
 *
 * @param scene_handle scene handle
 * @param out_words output words, or zero to count only
 * @param max_entries number of five-word entries that fit in the output
 * @return the number of realized atlases, or -1 on error
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_text_atlases(uint32_t scene_handle, uint32_t out_words, uint32_t max_entries)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return -1;
    uint32_t* out = (uint32_t*)(uintptr_t)out_words;
    if (out == NULL && max_entries > 0)
        return _fail(scene, "missing WASM text atlas report output");
    const DvzScene* owner = scene->scene;
    uint32_t count = 0;
    for (uint32_t i = 0; i < owner->font_count; i++)
    {
        const DvzFont* font = &owner->fonts[i];
        if (font->scene == NULL)
            continue;
        for (uint32_t j = 0; j < DVZ_SCENE_MAX_TEXT_ATLASES_PER_FONT; j++)
        {
            const DvzTextAtlasCacheEntry* entry = &font->atlas_entries[j];
            if (!entry->active || entry->atlas == NULL)
                continue;
            if (out != NULL && count < max_entries)
            {
                const DvzTextAtlasInfo info = dvz_text_atlas_info(entry->atlas);
                uint32_t* words = out + 5u * count;
                words[0] = (uint32_t)font->source_id;
                words[1] = (uint32_t)entry->request_spec.backend;
                words[2] = (uint32_t)info.backend;
                words[3] = (uint32_t)lroundf(entry->request_spec.em_px * 1000.0f);
                words[4] = info.glyph_count;
            }
            count++;
        }
    }
    return (int)count;
}



/**
 * Build the browser frame emission config for one figure.
 *
 * The figure selects the color pipeline exactly as native views do. Legacy output into the
 * linear browser target then runs the final pass that decodes the encoded working color.
 *
 * @param scene scene wrapper
 * @param figure emitted figure
 * @return emission config
 */
static DvzFramePlanEmitConfig
_wasm_emit_config(const DvzWasmApiScene* scene, const DvzFigure* figure)
{
    ANN(scene);
    ANN(figure);
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    emit_cfg.color_pipeline = dvz_figure_color_pipeline(figure);
    if (scene->transparent_output)
        emit_cfg.flags |= DVZ_FRAME_PLAN_EMIT_TRANSPARENT;
    emit_cfg.external_color_target = true;
    emit_cfg.color_target_id = 0;
    emit_cfg.color_target_format = scene->color_format;
    emit_cfg.target_width = scene->width;
    emit_cfg.target_height = scene->height;
    emit_cfg.device_scale_x = scene->device_scale_x > 0.0f ? scene->device_scale_x : 1.0f;
    emit_cfg.device_scale_y = scene->device_scale_y > 0.0f ? scene->device_scale_y : 1.0f;
    return emit_cfg;
}



/**
 * Report each newly realized text atlas whose backend differs from the requested one.
 *
 * Builds without a runtime MSDF generator realize MSDF requests outside the embedded
 * printable-ASCII products as STB SDF atlases. That adaptation is expected, so it is reported as
 * one INFO diagnostic per realization (never an error and never on stderr), next to the
 * five-word dvz_wasm_api_text_atlases() report.
 *
 * @param scene scene wrapper
 */
static const char* _text_backend_name(DvzTextAtlasBackend backend)
{
    switch (backend)
    {
    case DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP:
        return "builtin bitmap";
    case DVZ_TEXT_ATLAS_BACKEND_FREETYPE_BITMAP:
        return "FreeType bitmap";
    case DVZ_TEXT_ATLAS_BACKEND_STB_SDF:
        return "STB SDF";
    case DVZ_TEXT_ATLAS_BACKEND_MSDF:
        return "MSDF";
    default:
        return "unknown";
    }
}



static void _report_text_adaptations(DvzWasmApiScene* scene)
{
    DvzScene* owner = scene->scene;
    for (uint32_t i = 0; i < owner->font_count; i++)
    {
        DvzFont* font = &owner->fonts[i];
        if (font->scene == NULL)
            continue;
        for (uint32_t j = 0; j < DVZ_SCENE_MAX_TEXT_ATLASES_PER_FONT; j++)
        {
            DvzTextAtlasCacheEntry* entry = &font->atlas_entries[j];
            if (!entry->active || entry->atlas == NULL)
                continue;
            const DvzTextAtlasInfo info = dvz_text_atlas_info(entry->atlas);
            if (info.backend == entry->request_spec.backend ||
                entry->reported_generation == info.generation)
                continue;
            entry->reported_generation = info.generation;
            char message[192] = {0};
            snprintf(
                message, sizeof(message),
                "text atlas adaptation: requested %s realized as %s (font source %d, em %.3f px, "
                "%u glyphs)",
                _text_backend_name(entry->request_spec.backend), _text_backend_name(info.backend),
                (int)font->source_id, (double)entry->request_spec.em_px, info.glyph_count);
            (void)dvz_diagnostic_report_add_with_severity(
                &scene->report, DVZ_DIAGNOSTIC_SEVERITY_INFO, message);
        }
    }
}



static int
_emit_frame_artifact(uint32_t scene_handle, uint32_t figure_handle, const char* failure_message)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    DvzWasmApiFigure* figure = _figure(figure_handle);
    if (scene == NULL || figure == NULL || figure->owner != scene || figure->figure == NULL)
    {
        int ret = _fail(scene, failure_message);
        if (scene != NULL)
            scene->packet_status = -1;
        return ret;
    }
    _clear_payload(scene);

    DvzFramePlanEmitConfig emit_cfg = _wasm_emit_config(scene, figure->figure);
    uint64_t next_frame_index = scene->frame_index + 1;
    uint64_t next_resource_version = scene->resource_version + 1;
    scene->frame_artifact = _scene_emit_frame_artifact(
        figure->figure, &scene->caps, &scene->report, &emit_cfg, next_resource_version,
        next_frame_index);
    if (scene->frame_artifact == NULL)
    {
        if (dvz_diagnostic_report_count(&scene->report) == 0)
            (void)dvz_diagnostic_report_add(&scene->report, "WASM scene frame emission failed");
        scene->packet_status = -1;
        return -1;
    }
    if (dvz_diagnostic_report_error_count(&scene->report) > 0)
    {
        dvz_scene_frame_artifact_destroy(scene->frame_artifact);
        scene->frame_artifact = NULL;
        scene->packet_status = -1;
        return -1;
    }

    scene->frame_index = next_frame_index;
    scene->resource_version = next_resource_version;
    if (dvz_scene_frame_artifact_status(scene->frame_artifact) !=
        DVZ_SCENE_FRAME_ARTIFACT_STATUS_OK)
    {
        (void)_fail(scene, "WASM DRP2 packet encoding failed");
        dvz_scene_frame_artifact_destroy(scene->frame_artifact);
        scene->frame_artifact = NULL;
        scene->packet_status = -2;
        return -1;
    }
    scene->packet_status = 0;
    _report_text_adaptations(scene);
    return 0;
}



static int _emit(uint32_t scene_handle, uint32_t figure_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (_emit_frame_artifact(scene_handle, figure_handle, "invalid WASM emit request") != 0)
        return -1;
    scene = _scene(scene_handle);
    ANN(scene);
    scene->json = dvz_scene_frame_artifact_json(scene->frame_artifact, "wasm_api_scene");
    if (scene->json == NULL)
    {
        scene->packet_status = -3;
        return _fail(scene, "WASM frame artifact JSON serialization failed");
    }
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_emit(uint32_t scene_handle, uint32_t figure_handle)
{
    return _emit(scene_handle, figure_handle);
}



static int _emit_packets(uint32_t scene_handle, uint32_t figure_handle)
{
    return _emit_frame_artifact(scene_handle, figure_handle, "invalid WASM packet emit request");
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_emit_packets(uint32_t scene_handle, uint32_t figure_handle)
{
    return _emit_packets(scene_handle, figure_handle);
}


EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_runtime_reset(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return -1;
    _clear_payload(scene);
    if (!_scene_runtime_emitter_reset(scene->scene))
        return _fail(scene, "WASM runtime emitter reset failed");
    return 0;
}


EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_release_packets(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL)
        return -1;
    if (scene->frame_artifact != NULL)
    {
        dvz_scene_frame_artifact_destroy(scene->frame_artifact);
        scene->frame_artifact = NULL;
    }
    scene->packet_status = 0;
    return 0;
}
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_payload_ptr(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    return scene != NULL && scene->json != NULL ? (uint32_t)(uintptr_t)scene->json : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_payload_size(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    return scene != NULL && scene->json != NULL ? (uint32_t)strlen(scene->json) : 0;
}



static bool _valid_packet_kind(uint32_t kind)
{
    return kind >= DVZ_DRP2_PACKET_SETUP && kind <= DVZ_DRP2_PACKET_FRAME;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_packet_status(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL)
        return -1;
    return scene->packet_status;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_packet_ptr(uint32_t scene_handle, uint32_t kind)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene != NULL && kind == DVZ_WASM_SCENE_CALLS_VIEW_PACKET_KIND)
        return (uint32_t)(uintptr_t)scene->calls_view_packet;
    if (scene == NULL || !_valid_packet_kind(kind))
        return 0;
    const void* ptr = NULL;
    (void)dvz_scene_frame_artifact_get_packet(
        scene->frame_artifact, (DvzDrp2PacketKind)kind, &ptr, NULL, NULL, NULL);
    return ptr != NULL ? (uint32_t)(uintptr_t)ptr : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_packet_size(uint32_t scene_handle, uint32_t kind)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene != NULL && kind == DVZ_WASM_SCENE_CALLS_VIEW_PACKET_KIND)
        return scene->calls_view_packet_size <= UINT32_MAX
                   ? (uint32_t)scene->calls_view_packet_size
                   : 0;
    uint64_t size = 0;
    if (scene != NULL && _valid_packet_kind(kind))
    {
        (void)dvz_scene_frame_artifact_get_packet(
            scene->frame_artifact, (DvzDrp2PacketKind)kind, NULL, &size, NULL, NULL);
    }
    return size <= UINT32_MAX ? (uint32_t)size : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_packet_arena_ptr(uint32_t scene_handle, uint32_t kind)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene != NULL && kind == DVZ_WASM_SCENE_CALLS_VIEW_PACKET_KIND)
        return (uint32_t)(uintptr_t)scene->calls_view_arena;
    if (scene == NULL || !_valid_packet_kind(kind))
        return 0;
    const void* ptr = NULL;
    (void)dvz_scene_frame_artifact_get_packet(
        scene->frame_artifact, (DvzDrp2PacketKind)kind, NULL, NULL, &ptr, NULL);
    return ptr != NULL ? (uint32_t)(uintptr_t)ptr : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_packet_arena_size(uint32_t scene_handle, uint32_t kind)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene != NULL && kind == DVZ_WASM_SCENE_CALLS_VIEW_PACKET_KIND)
        return scene->calls_view_arena_size <= UINT32_MAX ? (uint32_t)scene->calls_view_arena_size
                                                          : 0;
    uint64_t size = 0;
    if (scene != NULL && _valid_packet_kind(kind))
    {
        (void)dvz_scene_frame_artifact_get_packet(
            scene->frame_artifact, (DvzDrp2PacketKind)kind, NULL, NULL, NULL, &size);
    }
    return size <= UINT32_MAX ? (uint32_t)size : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_resource_version(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene != NULL && scene->frame_artifact != NULL)
    {
        uint64_t resource_version =
            dvz_scene_frame_artifact_resource_version(scene->frame_artifact);
        return resource_version <= UINT32_MAX ? (uint32_t)resource_version : 0;
    }
    return scene != NULL && scene->resource_version <= UINT32_MAX
               ? (uint32_t)scene->resource_version
               : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_frame_index(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene != NULL && scene->frame_artifact != NULL)
    {
        uint64_t frame_index = dvz_scene_frame_artifact_frame_index(scene->frame_artifact);
        return frame_index <= UINT32_MAX ? (uint32_t)frame_index : 0;
    }
    return scene != NULL && scene->frame_index <= UINT32_MAX ? (uint32_t)scene->frame_index : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_diagnostic_count(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    return scene != NULL ? dvz_diagnostic_report_count(&scene->report) : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_diagnostic(uint32_t scene_handle, uint32_t index)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    const char* diagnostic =
        scene != NULL ? dvz_diagnostic_report_get(&scene->report, index) : NULL;
    return diagnostic != NULL ? (uint32_t)(uintptr_t)diagnostic : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_diagnostic_severity(uint32_t scene_handle, uint32_t index)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    return scene != NULL ? (uint32_t)dvz_diagnostic_report_get_severity(&scene->report, index)
                         : (uint32_t)DVZ_DIAGNOSTIC_SEVERITY_FATAL;
}
