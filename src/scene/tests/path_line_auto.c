/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path AUTO line mode tests                                                                    */
/*************************************************************************************************/

/*
 * The AUTO decision, its execution scope and its transactions. Every profile here is a
 * synthetic test row installed through `scene->test`; none is a measurement. End-to-end checks
 * assert the emitted compute dispatches and draws together with the committed status.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "core/figure_emit_internal.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/scene.h"
#include "helpers.h"
#include "path/auto.h"
#include "path/auto_core.h"
#include "path/envelope.h"
#include "path/line_mode.h"
#include "scene_emit/path_envelope_layout.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define AUTO_ROWS 4096u
#define AUTO_W    32u
#define AUTO_H    24u

/* Synthetic scope: not a real device. */
static const DvzSceneExecKey AUTO_KEY = {
    DVZ_SCENE_EXECUTOR_VKLITE, DVZ_SCENE_EXEC_REGIME_NATIVE_BORROWED, 0x1234u, 0x5678u, 0x9u,
    0x403000u, 1u, 1u, 1u};



/**
 * Return one known simple draw for pure policy tests; this is not a measured rendering domain.
 *
 * @return synthetic draw facts
 */
static DvzPathAutoRenderFacts _auto_render(void)
{
    return (DvzPathAutoRenderFacts){.known = true, .draws = 1, .pass_mask = 1, .sample_mask = 1,
                                   .color_count = 1, .colors = {37}, .max_color_attachments = 1,
                                   .tuple_signature = 1, .raster_pixels = 1, .width_px = 2,
                                   .raster_width_min = 1, .raster_width_max = 1,
                                   .raster_height_min = 1, .raster_height_max = 1};
}

typedef struct
{
    uint32_t dispatches;     /* envelope compute dispatches */
    uint32_t envelope_draws; /* non-indexed draws of 6 vertices */
    uint32_t envelope_instances;
    uint32_t indexed_draws; /* stroked draws */
    uint32_t last_index_count;
    uint32_t style_writes;
    uint64_t envelope_upload_bytes;
    uint64_t envelope_allocation_bytes;
    uint32_t envelope_allocations;
    uint64_t stroke_upload_bytes;
} AutoFacts;

typedef struct AutoObservation
{
    DvzPathAutoInput input;
    DvzPathLineMode requested;
    uint32_t count;
} AutoObservation;



/**
 * Copy actual planning facts without prewarming any source or changing the requested mode.
 *
 * @param visual_id visual identity
 * @param attach_serial attachment identity
 * @param requested requested line mode
 * @param input normalized cost inputs
 * @param user_data receiving observation
 */
static void _auto_observe(
    DvzId visual_id, uint64_t attach_serial, DvzPathLineMode requested,
    const DvzPathAutoInput* input, void* user_data)
{
    (void)visual_id;
    (void)attach_serial;
    AutoObservation* observation = user_data;
    observation->input = *input;
    observation->requested = requested;
    observation->count++;
}



/**
 * Return a valid synthetic row: every envelope term zero, one unit per STROKED segment,
 * ENTER 0.5, STAY 0.75, measured cold terms of zero cost and no warning boundary.
 *
 * @return the row
 */
static DvzPathAutoProfile _auto_profile(void)
{
    DvzPathAutoProfile p;
    dvz_memset(&p, sizeof(p), 0, sizeof(p));
    p.key = AUTO_KEY;
    p.min_span_samples = 1;
    p.max_span_samples = UINT64_C(1) << 40;
    p.max_slots = UINT64_C(1) << 40;
    p.max_windows = UINT64_C(1) << 20;
    p.max_segments = UINT64_C(1) << 40;
    p.max_capacity = UINT64_MAX;
    p.max_prepare_samples = p.max_style_samples = UINT64_MAX;
    p.max_upload_bytes = p.max_allocation_bytes = UINT64_MAX;
    p.max_stroke_rebuild_samples = p.max_stroke_upload_bytes = UINT64_MAX;
    p.max_stroke_allocation_bytes = UINT64_MAX;
    p.render = _auto_render();
    p.render.draws = 16;
    p.render.flags = p.render.pass_mask = p.render.sample_mask = UINT32_MAX;
    p.render.depth_compare_mask = UINT32_MAX;
    p.render.raster_pixels = UINT64_MAX;
    p.render.max_color_attachments = 8;
    p.render.color_count = 6;
    const uint32_t formats[6] = {37, 43, 44, 50, 97, 109};
    dvz_memcpy(p.render.colors, sizeof(p.render.colors), formats, sizeof(formats));
    p.render.depth_count = 3;
    p.render.depths[0] = 126;
    p.render.depths[1] = 129;
    p.render.depths[2] = 130;
    p.max_width_px = 1e30;
    p.min_raster_width = p.min_raster_height = 1;
    p.max_raster_width = p.max_raster_height = DVZ_PATH_AUTO_RASTER_MAX_EXTENT;
    p.stroke_segment = 1.0;
    p.cold_measured = true;
    p.stroke_cold_measured = true;
    p.setup_measured = true;
    p.enter = 0.5;
    p.stay = 0.75;
    return p;
}



/**
 * Replace the calibration rows of a scene with test rows.
 *
 * @param scene the scene
 * @param rows the rows, owned by the test
 * @param count the row count
 */
static void _auto_install(DvzScene* scene, const DvzPathAutoProfile* rows, uint32_t count)
{
    scene->test.auto_profiles_override = true;
    scene->test.auto_profiles = rows;
    scene->test.auto_profile_count = count;
}



/**
 * Collect the envelope dispatches and the draws of one stream.
 *
 * @param stream the stream
 * @param out output facts
 */
static void _auto_facts(const DvzDrp2CommandStream* stream, AutoFacts* out)
{
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    bool envelope = false;
    uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL)
            continue;
        if (cmd->type == DVZ_DRP2_COMMAND_SET_PIPELINE)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.set_pipeline.pipeline_id);
            envelope = label != NULL && strstr(label, "path_envelope_") != NULL &&
                       strstr(label, "_comp") != NULL;
        }
        if (cmd->type == DVZ_DRP2_COMMAND_DISPATCH_WORKGROUPS && envelope)
            out->dispatches++;
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW && cmd->u.draw.vertex_count == 6)
        {
            out->envelope_draws++;
            out->envelope_instances = cmd->u.draw.instance_count;
        }
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
        {
            out->indexed_draws++;
            out->last_index_count = cmd->u.draw_indexed.index_count;
        }
        if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
            if (label != NULL && strstr(label, "_envelope_style") != NULL)
                out->style_writes++;
            if (label != NULL && strstr(label, "_envelope_") != NULL)
                out->envelope_upload_bytes += cmd->u.write_buffer.size;
            else if (label != NULL)
            {
                const char* names[] = {"_position_start", "_position", "_position_end",
                                       "_position_next", "_color", "_line_width", "_path_flags",
                                       "_path_distance", "_index"};
                size_t len = strlen(label);
                for (uint32_t j = 0; j < 9; j++)
                {
                    size_t suffix = strlen(names[j]);
                    if (len >= suffix && strcmp(label + len - suffix, names[j]) == 0)
                        out->stroke_upload_bytes += cmd->u.write_buffer.size;
                }
            }
        }
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_BUFFER)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.create_buffer.id);
            if (label != NULL && strstr(label, "_envelope_") != NULL)
            {
                out->envelope_allocation_bytes += cmd->u.create_buffer.size;
                out->envelope_allocations++;
            }
        }
    }
}



/**
 * Emit one figure through the private owner entry, as the native app route does.
 *
 * @param figure the figure
 * @param exec the execution scope, NULL for UNKNOWN
 * @param target_width physical target width, 0 for the figure width
 * @param facts optional output facts
 * @return whether the emission succeeded
 */
static bool _auto_emit_target(
    DvzFigure* figure, const DvzSceneExecKey* exec, uint32_t target_width, AutoFacts* facts)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = target_width > 0 ? target_width : figure->width;
    cfg.target_height = figure->height;
    DvzSceneFrameArtifact* artifact =
        _scene_figure_emit_frame_exec(figure, &caps, &report, &cfg, exec);
    if (artifact == NULL)
        return false;
    const DvzDrp2CommandStream* stream = dvz_scene_frame_artifact_stream(artifact);
    bool ok = stream != NULL &&
              dvz_scene_frame_artifact_status(artifact) == DVZ_SCENE_FRAME_ARTIFACT_STATUS_OK;
    if (ok && facts != NULL)
        _auto_facts(stream, facts);
    dvz_scene_frame_artifact_destroy(artifact);
    return ok;
}



/**
 * Emit one figure at its logical size through the private owner entry.
 *
 * @param figure the figure
 * @param exec the execution scope, NULL for UNKNOWN
 * @param facts optional output facts
 * @return whether the emission succeeded
 */
static bool _auto_emit(DvzFigure* figure, const DvzSceneExecKey* exec, AutoFacts* facts)
{
    return _auto_emit_target(figure, exec, 0, facts);
}



/**
 * Emit one figure while one named payload append fails once.
 *
 * @param suite the test suite, for the expected error
 * @param figure the figure
 * @param name the payload name
 * @return whether the emission failed on the injected payload
 */
static bool _auto_emit_fails_on(TstContext* suite, DvzFigure* figure, const char* name)
{
    DvzScene* scene = figure->scene;
    size_t size = sizeof(scene->test.fail_payload_name);
    dvz_memcpy(scene->test.fail_payload_name, size, name, strlen(name) + 1);
    scene->test.fail_payload_skip = 0;
    tst_expect_error_begin(suite);
    bool ok = _auto_emit(figure, &AUTO_KEY, NULL);
    (void)tst_expect_error_end(suite);
    bool fired = scene->test.fail_payload_name[0] == '\0';
    scene->test.fail_payload_name[0] = '\0';
    return !ok && fired;
}



/**
 * Emit one figure and report whether a warning (or worse) was logged.
 *
 * @param suite the test suite
 * @param figure the figure
 * @param exec the execution scope
 * @param out_ok output emission success
 * @return whether a log at warning level or above was seen
 */
static bool _auto_emit_warns(
    TstContext* suite, DvzFigure* figure, const DvzSceneExecKey* exec, bool* out_ok)
{
    tst_expect_log_begin(suite, LOG_WARN);
    *out_ok = _auto_emit(figure, exec, NULL);
    return tst_expect_error_end(suite) == 0;
}



/**
 * Fill a path with one x-monotone run, a uniform colour and a uniform width.
 *
 * @param visual the path visual
 * @param n row count
 * @param rgba the colour
 * @param width the width
 * @return whether the data was set
 */
static bool _auto_fill(DvzVisual* visual, uint32_t n, DvzColor rgba, float width)
{
    vec3* position = (vec3*)dvz_calloc(n, sizeof(vec3));
    DvzColor* color = (DvzColor*)dvz_calloc(n, sizeof(DvzColor));
    float* widths = (float*)dvz_calloc(n, sizeof(float));
    bool ok = position != NULL && color != NULL && widths != NULL && n >= 2;
    for (uint32_t i = 0; ok && i < n; i++)
    {
        position[i][0] = -0.95f + 1.9f * (float)((double)i / (double)(n - 1));
        position[i][1] = 0.5f * sinf(0.01f * (float)i);
        position[i][2] = 0.0f;
        color[i] = rgba;
        widths[i] = width;
    }
    ok = ok && dvz_visual_set_data(visual, "position", position, n) == DVZ_OK &&
         dvz_visual_set_data(visual, "color", color, n) == DVZ_OK &&
         dvz_visual_set_data(visual, "line_width", widths, n) == DVZ_OK;
    dvz_free(position);
    dvz_free(color);
    dvz_free(widths);
    return ok;
}



/**
 * Set a uniform value on every row of a float or colour attribute.
 *
 * @param visual the path visual
 * @param n row count
 * @param rgba colour, used when `width` is negative
 * @param width uniform width, or negative to set the colour
 * @return whether the data was set
 */
static bool _auto_uniform(DvzVisual* visual, uint32_t n, DvzColor rgba, float width)
{
    bool ok = false;
    if (width >= 0.0f)
    {
        float* w = (float*)dvz_calloc(n, sizeof(float));
        for (uint32_t i = 0; w != NULL && i < n; i++)
            w[i] = width;
        ok = w != NULL && dvz_visual_set_data(visual, "line_width", w, n) == DVZ_OK;
        dvz_free(w);
        return ok;
    }
    DvzColor* c = (DvzColor*)dvz_calloc(n, sizeof(DvzColor));
    for (uint32_t i = 0; c != NULL && i < n; i++)
        c[i] = rgba;
    ok = c != NULL && dvz_visual_set_data(visual, "color", c, n) == DVZ_OK;
    dvz_free(c);
    return ok;
}



/**
 * Return the committed status of a path's single attachment in one panel.
 *
 * @param panel the panel
 * @param visual the path visual
 * @return the status
 */
static DvzPathLineStatus _auto_status(const DvzPanel* panel, const DvzVisual* visual)
{
    DvzPathLineStatus status = {0};
    (void)dvz_panel_path_line_status(panel, visual, &status);
    return status;
}



/**
 * Return whether a committed status is the AUTO envelope of an actual envelope draw.
 *
 * @param s the status
 * @param f the emitted facts
 * @return whether status and packets agree on ENVELOPE
 */
static bool _auto_is_envelope(const DvzPathLineStatus* s, const AutoFacts* f)
{
    return s->requested == DVZ_PATH_LINE_AUTO && s->effective == DVZ_PATH_LINE_ENVELOPE &&
           s->reason == DVZ_PATH_LINE_REASON_NONE &&
           (s->status_flags & DVZ_PATH_LINE_STATUS_REQUEST_FAILED) == 0 &&
           (s->status_flags & DVZ_PATH_LINE_STATUS_SPAN_KNOWN) != 0 && f->envelope_draws == 1 &&
           f->envelope_instances == s->submitted_instances &&
           s->submitted_instances == 4u * s->envelope_slots && f->indexed_draws == 0;
}



/**
 * Return whether a committed status is AUTO drawn STROKED, with a stroked draw only.
 *
 * @param s the status
 * @param f the emitted facts
 * @param reason the expected reason
 * @return whether status and packets agree on STROKED
 */
static bool
_auto_is_stroked(const DvzPathLineStatus* s, const AutoFacts* f, DvzPathLineReason reason)
{
    return s->requested == DVZ_PATH_LINE_AUTO && s->effective == DVZ_PATH_LINE_STROKED &&
           s->reason == reason && (s->status_flags & DVZ_PATH_LINE_STATUS_REQUEST_FAILED) == 0 &&
           f->envelope_draws == 0 && f->dispatches == 0 && f->indexed_draws >= 1;
}



/**
 * Create a scene, a figure, a full panel and an eligible AUTO path of AUTO_ROWS rows.
 *
 * @param out_scene output scene
 * @param out_figure output figure
 * @param out_panel output panel
 * @return the path, or NULL
 */
static DvzVisual*
_auto_setup(DvzScene** out_scene, DvzFigure** out_figure, DvzPanel** out_panel)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = scene != NULL ? dvz_figure(scene, AUTO_W, AUTO_H, 0) : NULL;
    DvzPanel* panel = figure != NULL ? dvz_panel_full(figure) : NULL;
    DvzVisual* path = scene != NULL ? dvz_path(scene, 0) : NULL;
    if (panel == NULL || path == NULL ||
        !_auto_fill(path, AUTO_ROWS, dvz_color_rgba(255, 255, 255, 255), 2.0f) ||
        dvz_panel_add_visual(panel, path, NULL) != DVZ_OK ||
        dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) != DVZ_OK)
        return NULL;
    *out_scene = scene;
    *out_figure = figure;
    *out_panel = panel;
    return path;
}



/*************************************************************************************************/
/*  Pure decision                                                                                */
/*************************************************************************************************/

/**
 * Distinguish categorical draw arrangements that share the same aggregate format/sample sets.
 *
 * @return zero on success
 */
static int _auto_render_tuple_domain(void)
{
    DvzFrameGraphResource resources[2] = {
        {.id = "auto_color0", .kind = DVZ_FRAME_GRAPH_RESOURCE_TEXTURE, .format = 37,
         .extent_kind = DVZ_FRAME_GRAPH_EXTENT_FIXED, .width = AUTO_W, .height = AUTO_H,
         .sample_count = 1},
        {.id = "auto_color1", .kind = DVZ_FRAME_GRAPH_RESOURCE_TEXTURE, .format = 37,
         .extent_kind = DVZ_FRAME_GRAPH_EXTENT_FIXED, .width = AUTO_W, .height = AUTO_H,
         .sample_count = 4},
    };
    DvzFrameGraphPass passes[2] = {
        {.color_attachment_count = 1, .color_attachments = {{.resource_id = "auto_color0"}}},
        {.color_attachment_count = 1, .color_attachments = {{.resource_id = "auto_color1"}}},
    };
    DvzFramePlanVisualMeta metadata[2] = {0};
    DvzFramePlanNode nodes[2] = {0};
    DvzFramePlan plan = {.graph_resources = resources, .graph_resource_count = 2,
                        .graph_passes = passes, .graph_pass_count = 2};
    for (uint32_t i = 0; i < 2; i++)
    {
        nodes[i].type = DVZ_FRAME_PLAN_NODE_RENDER;
        nodes[i].u.render.visual_count = 1;
        nodes[i].u.render.visual_metadata = &metadata[i];
        nodes[i].u.render.has_graph_pass_index = true;
        nodes[i].u.render.graph_pass_index = i;
        nodes[i].u.render.desc = (DvzPanelDesc){.width = 1, .height = 1};
        nodes[i].u.render.pass_role = i == 0 ? DVZ_FRAME_PLAN_RENDER_PASS_OPAQUE
                                           : DVZ_FRAME_PLAN_RENDER_PASS_GBUFFER;
    }
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.color_pipeline = DVZ_COLOR_PIPELINE_LINEAR_SRGB;
    cfg.target_width = AUTO_W;
    cfg.target_height = AUTO_H;
    DvzPathAutoRenderFacts before = {0}, swapped = {0};
    for (uint32_t i = 0; i < 2; i++)
        AT(_scene_path_auto_render_accumulate(&plan, &nodes[i], 0, &cfg, &before));
    resources[0].sample_count = 4;
    resources[1].sample_count = 1;
    for (uint32_t i = 0; i < 2; i++)
        AT(_scene_path_auto_render_accumulate(&plan, &nodes[i], 0, &cfg, &swapped));
    before.width_px = swapped.width_px = 2;
    AT(before.known && swapped.known && before.draws == swapped.draws);
    AT(before.pass_mask == swapped.pass_mask && before.sample_mask == swapped.sample_mask);
    AT(before.flags == swapped.flags && before.color_count == swapped.color_count);
    AT(before.tuple_signature != swapped.tuple_signature);
    DvzPathAutoProfile row = _auto_profile();
    row.exact_render = true;
    row.render = before;
    AT(_path_auto_render_in_domain(&row, &before));
    AT(!_path_auto_render_in_domain(&row, &swapped));
    AT(!_path_auto_render_same(&before, &swapped));

    // Reordering real draws preserves all aggregate sets but changes execution/setup scope.
    DvzPathAutoRenderFacts reversed = {0};
    for (uint32_t i = 2; i > 0; i--)
        AT(_scene_path_auto_render_accumulate(&plan, &nodes[i - 1], 0, &cfg, &reversed));
    reversed.width_px = 2;
    row.render = swapped;
    AT(!_path_auto_render_in_domain(&row, &reversed));
    AT(!_path_auto_render_same(&swapped, &reversed));

    // Depth state belongs to its particular draw, not merely the union over the attachment.
    metadata[0].depth_test_enabled = true;
    metadata[0].depth_compare_op = DVZ_COMPARE_OP_LESS;
    before = (DvzPathAutoRenderFacts){0};
    swapped = (DvzPathAutoRenderFacts){0};
    for (uint32_t i = 0; i < 2; i++)
        AT(_scene_path_auto_render_accumulate(&plan, &nodes[i], 0, &cfg, &before));
    metadata[0].depth_test_enabled = false;
    metadata[1].depth_test_enabled = true;
    metadata[1].depth_compare_op = DVZ_COMPARE_OP_LESS;
    for (uint32_t i = 0; i < 2; i++)
        AT(_scene_path_auto_render_accumulate(&plan, &nodes[i], 0, &cfg, &swapped));
    before.width_px = swapped.width_px = 2;
    AT(before.flags == swapped.flags && before.depth_compare_mask == swapped.depth_compare_mask);
    row.render = before;
    AT(_path_auto_render_in_domain(&row, &before));
    AT(!_path_auto_render_in_domain(&row, &swapped));
    AT(!_path_auto_render_same(&before, &swapped));
    metadata[0].depth_test_enabled = metadata[1].depth_test_enabled = false;

    // MRT attachment order is categorical even with the same format set and sample count.
    resources[0].sample_count = resources[1].sample_count = 1;
    resources[1].format = 97;
    passes[0].color_attachment_count = 2;
    memcpy(passes[0].color_attachments[1].resource_id, "auto_color1", sizeof("auto_color1"));
    before = (DvzPathAutoRenderFacts){0};
    swapped = (DvzPathAutoRenderFacts){0};
    AT(_scene_path_auto_render_accumulate(&plan, &nodes[0], 0, &cfg, &before));
    memcpy(passes[0].color_attachments[0].resource_id, "auto_color1", sizeof("auto_color1"));
    memcpy(passes[0].color_attachments[1].resource_id, "auto_color0", sizeof("auto_color0"));
    AT(_scene_path_auto_render_accumulate(&plan, &nodes[0], 0, &cfg, &swapped));
    before.width_px = swapped.width_px = 2;
    AT(before.known && swapped.known && before.color_count == 2 && swapped.color_count == 2);
    row.render = before;
    AT(_path_auto_render_in_domain(&row, &before));
    AT(!_path_auto_render_in_domain(&row, &swapped));
    AT(!_path_auto_render_same(&before, &swapped));
    row.render.tuple_signature = 0;
    AT(!_path_auto_profile_valid(&row));

    // Measure the actual viewport/scissor intersection for every draw, rather than a panel
    // allocation or a union area. The second viewport is TARGET but its scissor is half-width.
    nodes[1].u.render.desc.width = .5f;
    metadata[1].viewport_rect = DVZ_FRAME_PLAN_VIEWPORT_TARGET;
    DvzPathAutoRenderFacts dimensions = {0};
    for (uint32_t i = 0; i < 2; i++)
        AT(_scene_path_auto_render_accumulate(&plan, &nodes[i], 0, &cfg, &dimensions));
    AT(dimensions.known && dimensions.raster_width_min == AUTO_W / 2);
    AT(dimensions.raster_width_max == AUTO_W);
    AT(dimensions.raster_height_min == AUTO_H && dimensions.raster_height_max == AUTO_H);
    AT(dimensions.raster_pixels == AUTO_W * AUTO_H + AUTO_W / 2 * AUTO_H);
    return 0;
}



/**
 * Check priced bytes, preparation, a measured cold alternative and declared rendering limits.
 *
 * @return zero on success
 */
static int _auto_numeric_domain(void)
{
    DvzPathAutoProfile p = _auto_profile();
    p.min_span_samples = 4096;
    p.max_span_samples = 8192;
    DvzPathAutoInput in = {.work_known = true, .span_samples = 4095, .slots = 10,
                          .capacity = 10, .windows = 1, .stroke_segments = 10000,
                          .render = _auto_render()};
    AT(_path_auto_decide(&p, &in).detail[1] == 1);
    in.span_samples = 4096;
    AT(_path_auto_decide(&p, &in).effective == DVZ_PATH_LINE_ENVELOPE);
    in.span_samples = 8192;
    AT(_path_auto_decide(&p, &in).effective == DVZ_PATH_LINE_ENVELOPE);
    in.span_samples = 8193;
    AT(_path_auto_decide(&p, &in).detail[1] == 1);
    p.t_warn = 1;
    AT(!_path_auto_density_reached(&p, 4095, 1));
    p.min_span_samples = 8193;
    AT(!_path_auto_profile_valid(&p));

    p = _auto_profile();
    p.min_raster_width = 128;
    p.max_raster_width = 512;
    p.min_raster_height = p.max_raster_height = 192;
    DvzPathAutoRenderFacts measured = _auto_render();
    measured.raster_width_min = measured.raster_width_max = 512;
    measured.raster_height_min = measured.raster_height_max = 192;
    measured.raster_pixels = 512 * 192;
    p.render = measured;
    p.exact_render = true;
    AT(_path_auto_render_in_domain(&p, &measured));
    DvzPathAutoRenderFacts outside = measured;
    outside.raster_width_min = outside.raster_width_max = 256;
    outside.raster_height_min = outside.raster_height_max = 384;
    AT(outside.raster_pixels == measured.raster_pixels);
    AT(_path_auto_render_same(&measured, &outside));
    AT(!_path_auto_render_in_domain(&p, &outside));
    outside.raster_height_min = outside.raster_height_max = 192;
    outside.raster_pixels = 256 * 192;
    AT(_path_auto_render_same(&measured, &outside));
    AT(_path_auto_render_in_domain(&p, &outside));
    const double invalid[] = {0, -1, NAN, INFINITY, .5, DVZ_PATH_AUTO_RASTER_MAX_EXTENT + 1.0};
    for (uint32_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
    {
        DvzPathAutoRenderFacts unknown = measured;
        unknown.raster_height_min = invalid[i];
        AT(!_path_auto_render_in_domain(&p, &unknown));
        DvzPathAutoProfile bad = p;
        bad.min_raster_height = invalid[i];
        AT(!_path_auto_profile_valid(&bad));
    }
    outside = measured;
    outside.raster_width_min = 513;
    AT(!_path_auto_render_dimensions_valid(&outside));
    p.min_raster_width = 513;
    AT(!_path_auto_profile_valid(&p));
    return 0;
}



static int _auto_cost_work_domain(void)
{
    DvzPathAutoProfile p = _auto_profile();
    p.enter = p.stay = 10;
    p.draw_fixed = 100;
    p.upload_byte = 2;
    p.alloc_fixed = 5;
    p.alloc_byte = .5;
    p.prepare_sample = 3;
    p.style_sample = 2;
    DvzPathAutoInput in = {.work_known = true, .span_samples = 1000, .slots = 10,
                          .capacity = 16, .windows = 1, .stroke_segments = 1000,
                          .cache_hit = true, .cold_bytes = 100, .cold_alloc = true,
                          .allocation_bytes = 1200, .allocation_count = 3,
                          .prepare_samples = 32, .style_samples = 64};
    in.render = _auto_render();
    DvzPathAutoDecision d = _path_auto_decide(&p, &in);
    AT(d.effective == DVZ_PATH_LINE_ENVELOPE && d.envelope_ns == 1139);
    in.setup_draws = 1;
    p.setup_measured = false;
    AT(_path_auto_decide(&p, &in).detail[0] == DVZ_PATH_AUTO_SETUP_UNMEASURED);
    p.setup_measured = true;
    p.setup_fixed = 200;
    d = _path_auto_decide(&p, &in);
    AT(d.effective == DVZ_PATH_LINE_ENVELOPE && d.envelope_ns == 1339);
    in.setup_draws = 0;
    p.setup_fixed = 0;
    in.render.draws = 2;
    d = _path_auto_decide(&p, &in);
    AT(d.envelope_ns == 1239 && d.limit_ns == 20000);
    in.render.draws = 1;
    DvzPathAutoProfile bounded = p;
    bounded.max_capacity = 15;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 8);
    bounded = p;
    bounded.max_attachments = 1;
    in.attachment_count = 2;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 12);
    in.attachment_count = 0;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 12);
    in.attachment_count = 1;
    AT(_path_auto_decide(&bounded, &in).reason == DVZ_PATH_LINE_REASON_NONE);
    bounded = p;
    bounded.max_upload_bytes = 99;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 9);
    bounded = p;
    bounded.max_allocation_bytes = 1199;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 9);
    bounded = p;
    bounded.max_prepare_samples = 31;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 11);
    bounded = p;
    bounded.max_style_samples = 63;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 11);
    bounded = p;
    bounded.render.flags = 0;
    in.render.flags = DVZ_PATH_AUTO_DRAW_LOCAL;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 7);
    in.render.flags = 0;
    bounded = p;
    bounded.render.sample_mask = 1;
    in.render.sample_mask = 4;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 7);
    in.render.sample_mask = 1;
    bounded = p;
    bounded.render.color_count = 1;
    bounded.render.colors[0] = 97;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 7);
    bounded = p;
    bounded.max_width_px = 1;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 7);
    bounded = p;
    bounded.render.raster_pixels = 0;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 7);
    bounded = p;
    bounded.render.draws = 1;
    in.render.draws = 2;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 7);
    in.render.draws = 1;
    bounded = p;
    bounded.exact_render = true;
    bounded.render = in.render;
    in.render.settings_signature++;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 7);
    in.render.settings_signature--;
    in.render.flags = DVZ_PATH_AUTO_DRAW_DEPTH;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 7);
    in.render.flags = 0;
    AT(_path_auto_decide(&bounded, &in).effective == DVZ_PATH_LINE_ENVELOPE);
    in.render.known = false;
    AT(_path_auto_decide(&p, &in).reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);

    // Warm STROKED does not win by pretending an unmeasured rebuild has a positive cost.
    p = _auto_profile();
    p.draw_fixed = 600;
    in = (DvzPathAutoInput){.work_known = true, .span_samples = 1000, .slots = 10,
                           .capacity = 16, .windows = 1, .stroke_segments = 1000,
                           .cache_hit = true};
    in.render = _auto_render();
    AT(_path_auto_decide(&p, &in).reason == DVZ_PATH_LINE_REASON_BELOW_THRESHOLD);
    in.stroke_rebuild_samples = 1000;
    in.stroke_upload_bytes = 2000;
    in.stroke_allocation_bytes = 3000;
    in.stroke_allocation_count = 3;
    p.stroke_cold_measured = false;
    AT(_path_auto_decide(&p, &in).reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);
    p.draw_fixed = 100;
    d = _path_auto_decide(&p, &in);
    AT(d.effective == DVZ_PATH_LINE_ENVELOPE && d.stroke_lower_bound && d.limit_ns == 500);
    p.draw_fixed = 600;
    p.stroke_cold_measured = true;
    p.stroke_rebuild_sample = 1;
    p.stroke_upload_byte = .5;
    p.stroke_alloc_byte = 2;
    p.stroke_alloc_fixed = 10;
    d = _path_auto_decide(&p, &in);
    AT(d.effective == DVZ_PATH_LINE_ENVELOPE && d.limit_ns == 4515);
    bounded = p;
    bounded.max_stroke_rebuild_samples = 999;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 10);
    bounded = p;
    bounded.max_stroke_upload_bytes = 1999;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 10);
    bounded = p;
    bounded.max_stroke_allocation_bytes = 2999;
    AT(_path_auto_decide(&bounded, &in).detail[1] == 10);
    p.stroke_upload_byte = NAN;
    AT(!_path_auto_profile_valid(&p));
    p = _auto_profile();
    p.alloc_byte = INFINITY;
    AT(!_path_auto_profile_valid(&p));
    p = _auto_profile();
    p.style_sample = -1;
    AT(!_path_auto_profile_valid(&p));
    DvzSceneExecKey key = AUTO_KEY;
    key.validation = 0;
    AT(!_path_exec_key_known(&key));
    key.validation = 2;
    AT(_path_exec_key_known(&key) && !_path_exec_key_equal(&key, &AUTO_KEY));
    key = AUTO_KEY;
    key.memory_layout++;
    AT(!_path_exec_key_equal(&key, &AUTO_KEY));
    key.memory_layout = 0;
    AT(!_path_exec_key_known(&key));
    key = AUTO_KEY;
    key.device_settings++;
    AT(!_path_exec_key_equal(&key, &AUTO_KEY));
    key.device_settings = 0;
    AT(!_path_exec_key_known(&key));
    return 0;
}



/**
 * Check the pure decision: precedence, exact ENTER and STAY boundaries on either side, the §6
 * work counts, cold work, profile validation and exact scope matching, out-of-domain, overflow
 * and nonfinite inputs, the warning density boundary, and that no input yields THIN or AUTO.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_auto_decide(TstContext* suite, const TstCase* item)
{
    AT(_auto_render_tuple_domain() == 0);
    AT(_auto_numeric_domain() == 0);
    AT(_auto_cost_work_domain() == 0);
    ANN(suite);
    (void)item;
    DvzPathAutoProfile p = _auto_profile();
    AT(_path_auto_profile_valid(&p));
    DvzPathAutoInput in = {0};
    in.work_known = true;
    in.render = _auto_render();
    in.span_samples = 1000;
    in.slots = 10;
    in.capacity = 10;
    in.windows = 1;
    in.stroke_segments = 1000;
    DvzPathAutoDecision d = {0};

    // ENTER at equality and just above; STAY at equality and just above; the band between.
    p.draw_fixed = 500.0;
    d = _path_auto_decide(&p, &in);
    AT(d.effective == DVZ_PATH_LINE_ENVELOPE && d.reason == DVZ_PATH_LINE_REASON_NONE);
    AT(d.envelope_ns == 500.0 && d.limit_ns == 500.0);
    p.draw_fixed = nextafter(500.0, INFINITY);
    d = _path_auto_decide(&p, &in);
    AT(d.effective == DVZ_PATH_LINE_STROKED && d.reason == DVZ_PATH_LINE_REASON_BELOW_THRESHOLD);
    AT(d.detail[0] == 500 && d.detail[1] == 500);
    in.committed_envelope = true;
    d = _path_auto_decide(&p, &in);
    AT(d.effective == DVZ_PATH_LINE_ENVELOPE);
    p.draw_fixed = 750.0;
    AT(_path_auto_decide(&p, &in).effective == DVZ_PATH_LINE_ENVELOPE);
    p.draw_fixed = nextafter(750.0, INFINITY);
    d = _path_auto_decide(&p, &in);
    AT(d.effective == DVZ_PATH_LINE_STROKED && d.reason == DVZ_PATH_LINE_REASON_BELOW_THRESHOLD);
    p.draw_fixed = 600.0;
    AT(_path_auto_decide(&p, &in).effective == DVZ_PATH_LINE_ENVELOPE);
    in.committed_envelope = false;
    AT(_path_auto_decide(&p, &in).effective == DVZ_PATH_LINE_STROKED);

    // Each term multiplies exactly its §6 count; a cache hit costs the draw terms only.
    DvzPathAutoProfile unit = _auto_profile();
    unit.enter = unit.stay = 1e12;
    in.windows = 2;
    double* terms[] = {&unit.draw_fixed, &unit.draw_instance, &unit.view_fixed, &unit.scan_sample,
                       &unit.slot,       &unit.resolve_check, &unit.pass};
    const double miss[] = {1.0, 40.0, 1.0, 2000.0, 10.0, 160.0, 8.0};
    const double hit[] = {1.0, 40.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    for (uint32_t t = 0; t < sizeof(miss) / sizeof(miss[0]); t++)
    {
        *terms[t] = 1.0;
        in.cache_hit = false;
        d = _path_auto_decide(&unit, &in);
        AT(d.effective == DVZ_PATH_LINE_ENVELOPE && d.envelope_ns == miss[t]);
        in.cache_hit = true;
        d = _path_auto_decide(&unit, &in);
        AT(d.effective == DVZ_PATH_LINE_ENVELOPE && d.envelope_ns == hit[t]);
        *terms[t] = 0.0;
    }
    in.cache_hit = false;
    unit.stroke_fixed = 5.0;
    AT(_path_auto_decide(&unit, &in).limit_ns == 1e12 * 1005.0);
    unit.stroke_fixed = 0.0;

    // Cold work: priced only by measured cold terms, otherwise UNCALIBRATED.
    in.cold_bytes = 100;
    unit.upload_byte = 1.0;
    d = _path_auto_decide(&unit, &in);
    AT(d.effective == DVZ_PATH_LINE_ENVELOPE && d.envelope_ns == 100.0);
    in.cold_alloc = true;
    unit.alloc_fixed = 7.0;
    AT(_path_auto_decide(&unit, &in).envelope_ns == 107.0);
    unit.cold_measured = false;
    d = _path_auto_decide(&unit, &in);
    AT(d.effective == DVZ_PATH_LINE_STROKED && d.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);
    AT(d.detail[0] == DVZ_PATH_AUTO_COLD_UNMEASURED && d.detail[1] == 100);
    in.cold_bytes = 0;
    in.cold_alloc = false;
    AT(_path_auto_decide(&unit, &in).effective == DVZ_PATH_LINE_ENVELOPE);

    // Precedence: an eligibility or plan reason wins over everything, even with no profile.
    for (int r = DVZ_PATH_LINE_REASON_UNSUPPORTED_VISUAL_STATE;
         r <= DVZ_PATH_LINE_REASON_RESOURCE_LIMIT; r++)
    {
        DvzPathAutoInput bad = in;
        bad.reason = (DvzPathLineReason)r;
        bad.detail[0] = 3;
        bad.detail[1] = 4;
        bad.stroke_segments = 0;
        DvzPathAutoDecision a = _path_auto_decide(&unit, &bad);
        DvzPathAutoDecision b = _path_auto_decide(NULL, &bad);
        AT(a.effective == DVZ_PATH_LINE_STROKED && a.reason == (DvzPathLineReason)r);
        AT(a.detail[0] == 3 && a.detail[1] == 4);
        AT(b.effective == DVZ_PATH_LINE_STROKED && b.reason == (DvzPathLineReason)r);
    }

    // Hard output rule: 4S >= submitted segments, before calibration, whatever the cost.
    DvzPathAutoInput out = in;
    out.slots = 250;
    d = _path_auto_decide(&unit, &out);
    AT(d.reason == DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER);
    AT(d.detail[0] == 1000 && d.detail[1] == 1000);
    AT(_path_auto_decide(NULL, &out).reason == DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER);
    out.slots = 249;
    out.capacity = 249;
    AT(_path_auto_decide(&unit, &out).effective == DVZ_PATH_LINE_ENVELOPE);
    AT(_path_auto_decide(NULL, &out).reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);
    out.stroke_segments = 0;
    AT(_path_auto_decide(&unit, &out).reason == DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER);
    out.slots = UINT64_MAX / 4 + 1;
    out.stroke_segments = UINT64_MAX;
    d = _path_auto_decide(&unit, &out);
    AT(d.reason == DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER && d.detail[0] == UINT64_MAX);

    // No row, an invalid row, and every validation rule.
    d = _path_auto_decide(NULL, &in);
    AT(d.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED && d.detail[0] == DVZ_PATH_AUTO_NO_PROFILE);
    DvzPathAutoProfile v = _auto_profile();
    AT(_path_auto_profile_valid(&v));
    v.enter = 0.8;
    AT(!_path_auto_profile_valid(&v));
    d = _path_auto_decide(&v, &in);
    AT(d.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);
    AT(d.detail[0] == DVZ_PATH_AUTO_INVALID_PROFILE);
    v = _auto_profile();
    v.enter = 0.0;
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.stay = INFINITY;
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.scan_sample = NAN;
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.pass = INFINITY;
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.slot = -1.0;
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.stroke_segment = 0.0;
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.max_slots = 0;
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.t_warn = NAN;
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.upload_byte = NAN;
    AT(!_path_auto_profile_valid(&v));
    v.cold_measured = false; // unmeasured cold terms are not read
    AT(_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.key.regime = DVZ_SCENE_EXEC_REGIME_WEBGPU_RETIRE; // not a vklite regime
    AT(!_path_auto_profile_valid(&v));
    v = _auto_profile();
    v.key.executor = DVZ_SCENE_EXECUTOR_UNKNOWN;
    AT(!_path_auto_profile_valid(&v));

    // Out of the measured domain, overflowing counts and nonfinite predictions.
    v = _auto_profile();
    v.max_span_samples = 999;
    AT(_path_auto_decide(&v, &in).detail[0] == DVZ_PATH_AUTO_OUT_OF_DOMAIN);
    AT(_path_auto_decide(&v, &in).detail[1] == 1);
    v = _auto_profile();
    v.max_slots = 9;
    AT(_path_auto_decide(&v, &in).detail[1] == 2);
    v = _auto_profile();
    v.max_windows = 1;
    AT(_path_auto_decide(&v, &in).detail[1] == 3);
    v = _auto_profile();
    v.max_segments = 999;
    AT(_path_auto_decide(&v, &in).detail[1] == 4);
    DvzPathAutoInput zero = in;
    zero.slots = 0;
    AT(_path_auto_decide(&unit, &zero).detail[1] == 2);
    v = _auto_profile();
    v.max_windows = UINT64_MAX;
    DvzPathAutoInput huge = in;
    huge.windows = UINT64_MAX / 2;
    d = _path_auto_decide(&v, &huge);
    AT(d.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED && d.detail[1] == 5);
    v = _auto_profile();
    v.draw_instance = DBL_MAX;
    d = _path_auto_decide(&v, &in);
    AT(d.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED && d.detail[0] == DVZ_PATH_AUTO_NONFINITE);
    v = _auto_profile();
    v.stroke_segment = DBL_MAX;
    v.stay = 2.0;
    in.committed_envelope = true;
    d = _path_auto_decide(&v, &in);
    AT(d.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED && d.detail[0] == DVZ_PATH_AUTO_NONFINITE);
    in.committed_envelope = false;

    // Exact scope matching: every field, and never for an unknown or inconsistent key.
    DvzPathAutoProfile rows[2] = {_auto_profile(), _auto_profile()};
    rows[1].key.regime = DVZ_SCENE_EXEC_REGIME_NATIVE_OWNED;
    AT(_path_auto_profile_match(rows, 2, &AUTO_KEY, NULL) == &rows[0]);
    DvzSceneExecKey k = AUTO_KEY;
    k.regime = DVZ_SCENE_EXEC_REGIME_NATIVE_OWNED;
    AT(_path_auto_profile_match(rows, 2, &k, NULL) == &rows[1]);
    uint32_t* fields[] = {&k.vendor_id, &k.device_id, &k.driver_version, &k.api_version, &k.validation};
    for (uint32_t f = 0; f < 4; f++)
    {
        k = AUTO_KEY;
        (*fields[f])++;
        AT(_path_auto_profile_match(rows, 2, &k, NULL) == NULL);
    }
    k = AUTO_KEY;
    k.executor = DVZ_SCENE_EXECUTOR_WEBGPU;
    AT(_path_auto_profile_match(rows, 2, &k, NULL) == NULL);
    k.regime = DVZ_SCENE_EXEC_REGIME_UNKNOWN;
    AT(!_path_exec_key_known(&k));
    DvzSceneExecKey none = {0};
    DvzPathAutoProfile zero_row;
    dvz_memset(&zero_row, sizeof(zero_row), 0, sizeof(zero_row));
    AT(_path_auto_profile_match(&zero_row, 1, &none, NULL) == NULL);
    AT(_path_auto_profile_match(NULL, 0, &AUTO_KEY, NULL) == NULL);
    AT(_path_auto_profile_for(NULL, &AUTO_KEY, NULL) == NULL);

    // Distinct rendering domains of one exact device must coexist, independent of row order.
    rows[0] = _auto_profile();
    rows[1] = _auto_profile();
    rows[0].min_width_px = rows[0].max_width_px = 1.5;
    rows[1].min_width_px = rows[1].max_width_px = 2.75;
    DvzPathAutoRenderFacts selected = _auto_render();
    selected.width_px = 2.75;
    AT(_path_auto_profile_match(rows, 2, &AUTO_KEY, &selected) == &rows[1]);
    selected.width_px = 1.5;
    AT(_path_auto_profile_match(rows, 2, &AUTO_KEY, &selected) == &rows[0]);
    selected.width_px = 3.0;
    AT(_path_auto_profile_match(rows, 2, &AUTO_KEY, &selected) == &rows[0]);
    AT(!_path_auto_render_in_domain(&rows[0], &selected));
    selected.width_px = 2.75;
    selected.raster_height_max = rows[1].max_raster_height + 1;
    AT(_path_auto_profile_match(rows, 2, &AUTO_KEY, &selected) == &rows[0]);
    AT(!_path_auto_render_in_domain(&rows[0], &selected));
    selected = _auto_render();
    selected.width_px = 2.75;
    k = AUTO_KEY;
    k.driver_version++;
    AT(_path_auto_profile_match(rows, 2, &k, &selected) == NULL);
    DvzPathAutoProfile swapped[2] = {rows[1], rows[0]};
    AT(_path_auto_profile_match(swapped, 2, &AUTO_KEY, &selected) == &swapped[0]);

    DvzScene* warning_scene = dvz_scene();
    AT(warning_scene != NULL);
    _auto_install(warning_scene, rows, 2);
    AT(!_path_auto_warning_enabled(warning_scene, &AUTO_KEY));
    rows[1].t_warn = 128;
    AT(_path_auto_warning_enabled(warning_scene, &AUTO_KEY));
    AT(!_path_auto_warning_enabled(warning_scene, &k));
    dvz_scene_destroy(warning_scene);

    // Warning density: at the boundary, below it, empty draws and missing boundaries.
    v = _auto_profile();
    v.t_warn = 128.0;
    AT(_path_auto_density_reached(&v, 4096, 32));
    AT(!_path_auto_density_reached(&v, 4095, 32));
    AT(!_path_auto_density_reached(&v, 4096, 0));
    AT(!_path_auto_density_reached(&v, 0, 0));
    AT(!_path_auto_density_reached(NULL, 4096, 32));
    v.t_warn = 0.0;
    AT(!_path_auto_density_reached(&v, UINT64_MAX, 1));
    v.t_warn = 128.0;
    v.enter = 2.0; // invalid row
    AT(!_path_auto_density_reached(&v, 4096, 32));

    // No input, valid or not, yields THIN or AUTO; ENVELOPE only with no reason.
    uint64_t seed = 0x9e3779b97f4a7c15ull;
    for (uint32_t i = 0; i < 20000; i++)
    {
        uint64_t r[8];
        for (uint32_t j = 0; j < 8; j++)
        {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            r[j] = seed;
        }
        DvzPathAutoInput x = {0};
        x.work_known = true;
        x.render = _auto_render();
        x.reason = (DvzPathLineReason)((r[0] & 7) == 0 ? (r[0] >> 8) % 20 : 0);
        x.span_samples = r[1] >> (r[1] & 63);
        x.slots = r[2] >> (r[2] & 63);
        x.capacity = x.slots;
        x.windows = r[3] >> (r[3] & 63);
        x.stroke_segments = r[4] >> (r[4] & 63);
        x.cache_hit = (r[5] & 1) != 0;
        x.committed_envelope = (r[5] & 2) != 0;
        x.cold_bytes = (r[5] & 4) != 0 ? r[6] >> (r[6] & 63) : 0;
        x.cold_alloc = (r[5] & 8) != 0;
        DvzPathAutoProfile y = _auto_profile();
        y.draw_instance = (double)(r[7] & 0xffff) / 64.0;
        y.scan_sample = (double)((r[7] >> 16) & 0xff) / 256.0;
        y.pass = (double)((r[7] >> 24) & 0xffff);
        y.enter = 0.25 + (double)((r[7] >> 40) & 0xff) / 512.0;
        y.stay = y.enter + (double)((r[7] >> 48) & 0xff) / 512.0;
        y.max_windows = (r[5] & 16) != 0 ? UINT64_MAX : y.max_windows;
        DvzPathAutoDecision z = _path_auto_decide((r[5] & 32) != 0 ? NULL : &y, &x);
        AT(z.effective == DVZ_PATH_LINE_STROKED || z.effective == DVZ_PATH_LINE_ENVELOPE);
        if (z.effective == DVZ_PATH_LINE_ENVELOPE)
        {
            AT(x.reason == DVZ_PATH_LINE_REASON_NONE && z.reason == DVZ_PATH_LINE_REASON_NONE);
            AT(x.slots > 0 && 4 * x.slots < x.stroke_segments);
            AT(isfinite(z.envelope_ns) && z.envelope_ns <= z.limit_ns);
        }
        else
        {
            AT(z.reason != DVZ_PATH_LINE_REASON_NONE);
        }
    }
    return 0;
}



/*************************************************************************************************/
/*  Execution scope                                                                              */
/*************************************************************************************************/

/**
 * Check the execution scope: an unknown, mismatched or inconsistent scope and the empty
 * unqualified production scope draws STROKED with UNCALIBRATED; the owner scope is restored after the call,
 * so a later public emission is UNKNOWN; an invalid row never decides; the CURRENT query uses
 * the producer's decision; STROKED stays the default; explicit THIN stays THIN.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
/* CURRENT representation follows the figure's successful owner context, including empty frames. */
static int _auto_query_owner_context(TstContext* suite)
{
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, AUTO_W, AUTO_H, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);
    DvzPathAutoProfile rows[2] = {_auto_profile(), _auto_profile()};
    rows[1].key.driver_version++;
    rows[1].draw_fixed = 1e9;
    _auto_install(scene, rows, 2);
    // An empty successful frame establishes the actual owner before an attachment exists.
    AT(_auto_emit(figure, &AUTO_KEY, NULL));
    DvzVisual* path = dvz_path(scene, 0);
    AT(path != NULL);
    AT(_auto_fill(path, AUTO_ROWS, dvz_color_rgba(255, 255, 255, 255), 2.0f));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) == DVZ_OK);
    AT(_path_envelope_query_active(panel, path));
    AutoFacts facts = {0};
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    DvzPathLineStatus status = _auto_status(panel, path);
    AT(_auto_is_envelope(&status, &facts));

    // Hidden attachments keep their hysteresis, but must use the current figure owner.
    AT(dvz_visual_set_visible(path, false) == DVZ_OK);
    AT(_auto_emit(figure, &rows[1].key, NULL));
    AT(dvz_visual_set_visible(path, true) == DVZ_OK);
    AT(!_path_envelope_query_active(panel, path));
    AT(_auto_emit(figure, &rows[1].key, &facts));
    status = _auto_status(panel, path);
    AT(_auto_is_stroked(&status, &facts, DVZ_PATH_LINE_REASON_BELOW_THRESHOLD));

    // A failed attempt under a favorable owner must not replace the successful context.
    AT(_auto_emit_fails_on(suite, figure, "envelope_params"));
    AT(!_path_envelope_query_active(panel, path));
    AT(_auto_emit(figure, &rows[1].key, &facts));
    status = _auto_status(panel, path);
    AT(_auto_is_stroked(&status, &facts, DVZ_PATH_LINE_REASON_BELOW_THRESHOLD));

    // A successful public/unknown emission clears the known context, even while hidden.
    AT(_auto_emit(figure, &AUTO_KEY, NULL));
    AT(dvz_visual_set_visible(path, false) == DVZ_OK);
    AT(_auto_emit(figure, NULL, NULL));
    AT(dvz_visual_set_visible(path, true) == DVZ_OK);
    AT(!_path_envelope_query_active(panel, path));
    AT(_auto_emit(figure, NULL, &facts));
    status = _auto_status(panel, path);
    AT(_auto_is_stroked(&status, &facts, DVZ_PATH_LINE_REASON_UNCALIBRATED));
    dvz_scene_destroy(scene);
    return 0;
}


int test_scene_path_auto_scope(TstContext* suite, const TstCase* item)
{
    AT(_auto_query_owner_context(suite) == 0);
    ANN(suite);
    (void)item;
    DvzScene* scene = NULL;
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzVisual* path = _auto_setup(&scene, &figure, &panel);
    AT(path != NULL);
    DvzPathAutoProfile row = _auto_profile();
    AutoFacts f = {0};
    DvzPathLineStatus s = {0};

    // This synthetic verified scope has no measured production row.
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_UNCALIBRATED));
    AT(s.reason_detail[0] == DVZ_PATH_AUTO_NO_PROFILE);
    AT(s.submitted_segments == _path_line_stroked_segments(path));
    AT(!_path_envelope_query_active(panel, path));

    _auto_install(scene, &row, 1);
    AT(_auto_emit(figure, NULL, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_UNCALIBRATED));
    DvzSceneExecKey other = AUTO_KEY;
    other.driver_version++;
    AT(_auto_emit(figure, &other, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_UNCALIBRATED));
    other = AUTO_KEY;
    other.regime = DVZ_SCENE_EXEC_REGIME_NATIVE_OWNED;
    AT(_auto_emit(figure, &other, &f));
    AT(_auto_status(panel, path).reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);
    other = AUTO_KEY;
    other.executor = DVZ_SCENE_EXECUTOR_UNKNOWN;
    AT(_auto_emit(figure, &other, &f));
    AT(_auto_status(panel, path).reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);

    // The verified scope decides ENVELOPE, then is restored: nothing leaks to the next call.
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_envelope(&s, &f) && f.dispatches > 0 && s.compute_passes > 0);
    AT(!_path_exec_key_known(&figure->emit_exec));
    AT(!_path_exec_key_known(&figure->emit_exec_next));
    AT(_path_envelope_query_active(panel, path));

    // The public entry has no owner hand-over: UNKNOWN, despite the committed ENVELOPE.
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = AUTO_W;
    cfg.target_height = AUTO_H;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, NULL, NULL, &cfg);
    AT(stream != NULL);
    _auto_facts(stream, &f);
    _test_scene_stream_destroy(stream);
    s = _auto_status(panel, path);
    AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_UNCALIBRATED));
    // The CURRENT query resolves with the scope of that last emission: STROKED.
    AT(!_path_envelope_query_active(panel, path));

    // An invalid matched row never decides.
    row.enter = 0.9;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_UNCALIBRATED));
    AT(s.reason_detail[0] == DVZ_PATH_AUTO_INVALID_PROFILE);
    row = _auto_profile();

    // Query and producer share the decision: a costlier row turns the query STROKED.
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_is_envelope((s = _auto_status(panel, path), &s), &f));
    AT(_path_envelope_query_active(panel, path));
    row.draw_fixed = 1e9;
    AT(!_path_envelope_query_active(panel, path));
    row.draw_fixed = 0.0;
    AT(_path_envelope_query_active(panel, path));

    // STROKED stays the default; explicit THIN stays THIN under a favorable row.
    DvzVisual* plain = dvz_path(scene, 0);
    AT(plain != NULL && _auto_fill(plain, AUTO_ROWS, dvz_color_rgba(255, 255, 255, 255), 2.0f));
    AT(dvz_path_line_mode(plain) == DVZ_PATH_LINE_STROKED);
    AT(dvz_panel_add_visual(panel, plain, NULL) == DVZ_OK);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, plain);
    AT(s.requested == DVZ_PATH_LINE_STROKED && s.effective == DVZ_PATH_LINE_STROKED);
    AT(s.reason == DVZ_PATH_LINE_REASON_NONE && f.envelope_draws == 1 && f.indexed_draws == 1);
    AT(dvz_path_set_line_mode(plain, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, plain);
    AT(s.requested == DVZ_PATH_LINE_THIN && s.effective == DVZ_PATH_LINE_THIN);
    AT(f.envelope_draws == 1); // the AUTO path only
    AT(_auto_status(panel, path).effective == DVZ_PATH_LINE_ENVELOPE);

    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Hysteresis and attachments                                                                   */
/*************************************************************************************************/

/**
 * Check ENTER and STAY end to end at equality and one ulp above, the band between them read
 * from the committed effective mode, and the emitted packets of every step.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_auto_hysteresis(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = NULL;
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzVisual* path = _auto_setup(&scene, &figure, &panel);
    AT(path != NULL);
    DvzPathAutoProfile row = _auto_profile();
    _auto_install(scene, &row, 1);
    const double g = (double)_path_line_stroked_segments(path);
    AT(g == (double)(AUTO_ROWS - 1));
    AutoFacts f = {0};
    DvzPathLineStatus s = {0};

    // Equality at ENTER enters, and computes.
    row.draw_fixed = 0.5 * g;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_envelope(&s, &f) && f.dispatches > 0 && 4 * s.envelope_slots < g);
    AT(s.span_samples > 0 && s.span_samples <= AUTO_ROWS);

    // Inside the band, the committed ENVELOPE stays; the unchanged view reuses its results.
    row.draw_fixed = 0.5 * g + 1.0;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_envelope(&s, &f) && f.dispatches == 0 && s.compute_passes == 0);
    row.draw_fixed = 0.75 * g;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_is_envelope((s = _auto_status(panel, path), &s), &f));

    // One ulp above STAY leaves: STROKED with the predicted costs, from the stroke bundle.
    row.draw_fixed = nextafter(0.75 * g, INFINITY);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_BELOW_THRESHOLD));
    AT(s.reason_detail[0] == 3071 && s.reason_detail[1] == 3071);
    AT(s.submitted_segments == AUTO_ROWS - 1);
    AT(_visual_family_state(path)->path.gpu.index_count == 6u * (AUTO_ROWS - 1));
    AT((s.status_flags & DVZ_PATH_LINE_STATUS_SPAN_KNOWN) != 0 && s.span_samples > 0);
    AT(s.envelope_slots == 0 && s.submitted_instances == 0 && s.compute_passes == 0);

    // The same band now reads the committed STROKED: ENTER applies, so it stays STROKED.
    row.draw_fixed = 0.5 * g + 1.0;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_is_stroked(
        (s = _auto_status(panel, path), &s), &f, DVZ_PATH_LINE_REASON_BELOW_THRESHOLD));
    row.draw_fixed = nextafter(0.5 * g, INFINITY);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_status(panel, path).effective == DVZ_PATH_LINE_STROKED);
    row.draw_fixed = 0.5 * g;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_envelope(&s, &f) && f.dispatches > 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that one visual in two panels decides per attachment, with its own hysteresis.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_auto_attachments(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, AUTO_W, AUTO_H, 0);
    ANN(figure);
    DvzPanel* a = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.4375f, 1.0f});
    DvzPanel* b = dvz_panel(figure, &(DvzPanelDesc){0.4375f, 0.0f, 0.5625f, 1.0f});
    DvzVisual* path = dvz_path(scene, 0);
    AT(a != NULL && b != NULL && path != NULL);
    AT(_auto_fill(path, AUTO_ROWS, dvz_color_rgba(255, 255, 255, 255), 2.0f));
    AT(dvz_panel_add_visual(a, path, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(b, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) == DVZ_OK);
    DvzPathAutoProfile row = _auto_profile();
    _auto_install(scene, &row, 1);
    const double g = (double)_path_line_stroked_segments(path);
    AutoFacts f = {0};

    // Probe the slot counts with a permissive row.
    row.enter = row.stay = 1e9;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    DvzPathLineStatus sa = _auto_status(a, path), sb = _auto_status(b, path);
    AT(sa.effective == DVZ_PATH_LINE_ENVELOPE && sb.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(f.envelope_draws == 2);
    double narrow_slots = (double)sa.envelope_slots, large = (double)sb.envelope_slots;
    AT(narrow_slots > 0.0 && narrow_slots < large && large < 1.5 * narrow_slots);

    // A per-instance cost that only the narrow panel wins.
    row.enter = 0.5;
    row.stay = 0.75;
    row.draw_instance = 0.5 * (0.5 * g / (4.0 * narrow_slots) + 0.5 * g / (4.0 * large));
    // Reset the history first: a STROKED commit for both.
    row.draw_fixed = 1e9;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_status(a, path).effective == DVZ_PATH_LINE_STROKED);
    AT(_auto_status(b, path).effective == DVZ_PATH_LINE_STROKED);
    row.draw_fixed = 0.0;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    sa = _auto_status(a, path);
    sb = _auto_status(b, path);
    AT(sa.effective == DVZ_PATH_LINE_ENVELOPE && sb.effective == DVZ_PATH_LINE_STROKED);
    AT(sb.reason == DVZ_PATH_LINE_REASON_BELOW_THRESHOLD);
    AT(f.envelope_draws == 1 && f.indexed_draws == 1 && f.dispatches > 0);

    // A cost inside both bands: each attachment keeps its own committed mode.
    row.draw_instance = 0.5 * (0.5 * g / (4.0 * narrow_slots) + 0.75 * g / (4.0 * large));
    AT(row.draw_instance * 4.0 * narrow_slots > 0.5 * g && row.draw_instance * 4.0 * large <= 0.75 * g);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_status(a, path).effective == DVZ_PATH_LINE_ENVELOPE);
    AT(_auto_status(b, path).effective == DVZ_PATH_LINE_STROKED);
    AT(f.envelope_draws == 1 && f.indexed_draws == 1 && f.dispatches == 0);

    // A row measured for one attachment cannot claim that a shared STROKED rebuild is avoided.
    row.max_attachments = 1;
    row.draw_fixed = row.draw_instance = 0;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    sa = _auto_status(a, path);
    sb = _auto_status(b, path);
    AT(sa.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED && sa.reason_detail[1] == 12);
    AT(sb.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED && sb.reason_detail[1] == 12);
    AT(!_path_envelope_query_active(a, path));
    dvz_panel_destroy(b);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_status(a, path).effective == DVZ_PATH_LINE_ENVELOPE);

    // An attachment in another figure counts even when that figure is not being emitted.
    DvzFigure* other_figure = dvz_figure(scene, AUTO_W, AUTO_H, 0);
    DvzPanel* other_panel = dvz_panel_full(other_figure);
    AT(other_panel != NULL && dvz_panel_add_visual(other_panel, path, NULL) == DVZ_OK);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    sa = _auto_status(a, path);
    AT(sa.reason == DVZ_PATH_LINE_REASON_UNCALIBRATED && sa.reason_detail[1] == 12);
    AT(!_path_envelope_query_active(a, path));
    dvz_panel_destroy(other_panel);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_status(a, path).effective == DVZ_PATH_LINE_ENVELOPE);

    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Transactions                                                                                 */
/*************************************************************************************************/

/**
 * Check that failed emissions change no status and no hysteresis input, in both directions,
 * and that the next successful emission decides from the last successful commit.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_auto_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = NULL;
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzVisual* path = _auto_setup(&scene, &figure, &panel);
    AT(path != NULL);
    DvzPathAutoProfile row = _auto_profile();
    _auto_install(scene, &row, 1);
    const double g = (double)_path_line_stroked_segments(path);
    AutoFacts f = {0};

    // Committed STROKED inside the band.
    row.draw_fixed = 0.5 * g + 1.0;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    DvzPathLineStatus before = _auto_status(panel, path);
    AT(_auto_is_stroked(&before, &f, DVZ_PATH_LINE_REASON_BELOW_THRESHOLD));

    // An attempt that decides ENVELOPE, then fails on its compute parameters.
    row.draw_fixed = 0.5 * g;
    AT(_auto_emit_fails_on(suite, figure, "envelope_params"));
    DvzPathLineStatus after = _auto_status(panel, path);
    AT(after.emit_serial == before.emit_serial && after.effective == DVZ_PATH_LINE_STROKED);
    AT(after.reason == DVZ_PATH_LINE_REASON_BELOW_THRESHOLD);
    // The failed ENVELOPE never became hysteresis input: the band still reads ENTER.
    row.draw_fixed = 0.5 * g + 1.0;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_is_stroked(
        (after = _auto_status(panel, path), &after), &f, DVZ_PATH_LINE_REASON_BELOW_THRESHOLD));
    AT(after.emit_serial == before.emit_serial + 1);

    // Committed ENVELOPE, then an attempt that leaves it and fails on the stroke bundle.
    row.draw_fixed = 0.5 * g;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    before = _auto_status(panel, path);
    AT(_auto_is_envelope(&before, &f));
    row.draw_fixed = 1e9;
    AT(_auto_emit_fails_on(suite, figure, "position_start"));
    after = _auto_status(panel, path);
    AT(after.emit_serial == before.emit_serial && after.effective == DVZ_PATH_LINE_ENVELOPE);
    // The committed ENVELOPE is still the input: the band stays, from the reused results.
    row.draw_fixed = 0.75 * g;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    after = _auto_status(panel, path);
    AT(_auto_is_envelope(&after, &f) && f.dispatches == 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check cold work: without measured cold terms AUTO never enters from a cold emitter; an
 * emitter reset makes the next decision pay the buffer creation again, even under STAY.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_auto_cold(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = NULL;
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzVisual* path = _auto_setup(&scene, &figure, &panel);
    AT(path != NULL);
    DvzPathAutoProfile row = _auto_profile();
    _auto_install(scene, &row, 1);
    const double g = (double)_path_line_stroked_segments(path);
    AutoFacts f = {0};
    DvzPathLineStatus s = {0};

    // Cold and unmeasured: the positions and the single run table would upload.
    row.cold_measured = false;
    for (uint32_t i = 0; i < 2; i++)
    {
        AT(_auto_emit(figure, &AUTO_KEY, &f));
        s = _auto_status(panel, path);
        AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_UNCALIBRATED));
        AT(s.reason_detail[0] == DVZ_PATH_AUTO_COLD_UNMEASURED);
        AT(s.reason_detail[1] == 12u * AUTO_ROWS + 8u + 48u + 2u * 256u);
    }
    row.cold_measured = true;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_envelope(&s, &f) && f.dispatches > 0);

    // Warm: the creation cost is not paid again.
    row.alloc_fixed = 0.75 * g + 1.0;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_is_envelope((s = _auto_status(panel, path), &s), &f) && f.dispatches == 0);

    // Emitter reset: committed ENVELOPE is kept, but the next decision is cold.
    AT(_scene_runtime_emitter_reset(scene));
    s = _auto_status(panel, path);
    AT((s.status_flags & DVZ_PATH_LINE_STATUS_GPU_STATE_DROPPED) != 0);
    AT(s.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_BELOW_THRESHOLD));
    AT((s.status_flags & DVZ_PATH_LINE_STATUS_GPU_STATE_DROPPED) == 0);
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    AT(_auto_status(panel, path).effective == DVZ_PATH_LINE_STROKED);
    row.alloc_fixed = 0;
    AT(_auto_emit(figure, &AUTO_KEY, &f));
    s = _auto_status(panel, path);
    AT(_auto_is_envelope(&s, &f) && f.dispatches > 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Compare observed work with actual packet bytes without preparing caches before emission.
 *
 * @param suite suite for expected failures
 * @return zero on success
 */
static int _auto_observed_costs(TstContext* suite)
{
    DvzScene* scene = NULL;
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzVisual* path = _auto_setup(&scene, &figure, &panel);
    AT(path != NULL);
    DvzPathAutoProfile row = _auto_profile();
    _auto_install(scene, &row, 1);
    AutoObservation observation = {0};
    scene->test.auto_observe = _auto_observe;
    scene->test.auto_observe_data = &observation;
    AutoFacts facts = {0};
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    DvzPathAutoInput in = observation.input;
    AT(observation.count == 1 && observation.requested == DVZ_PATH_LINE_AUTO);
    AT(in.work_known && in.render.known && in.render.draws == 1);
    AT(in.setup_draws > 0);
    AT(in.cold_bytes == facts.envelope_upload_bytes);
    AT(in.allocation_bytes == facts.envelope_allocation_bytes);
    AT(in.allocation_count == facts.envelope_allocations && in.allocation_count > 0);
    AT(in.stroke_rebuild_samples == AUTO_ROWS && in.stroke_upload_bytes > 0);
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    in = observation.input;
    AT(in.cache_hit && in.cold_bytes == 0 && in.allocation_bytes == 0);
    AT(in.setup_draws == 0);
    AT(in.prepare_samples == 0 && in.style_samples == 0 && facts.envelope_upload_bytes == 0);

    // Seed a different committed tuple while keeping every aggregate and resident buffer.
    // Cached geometry alone must not qualify a changed pipeline arrangement as setup-warm.
    DvzPathLineAttachStatus* entry = _path_line_status_find(
        &_visual_family_state(path)->path.line, panel->visuals[0].attach_serial);
    AT(entry != NULL);
    entry->layout.auto_render.tuple_signature ^= UINT64_C(0x100000000);
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    AT(observation.input.cache_hit && observation.input.setup_draws == observation.input.render.draws);
    AT(observation.input.setup_draws > 0);
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    AT(observation.input.cache_hit && observation.input.setup_draws == 0);

    // Explicit ENVELOPE keeps its requested mode while exposing the same passive facts.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    AT(observation.requested == DVZ_PATH_LINE_ENVELOPE && observation.input.cache_hit);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) == DVZ_OK);
    AT(_auto_uniform(path, AUTO_ROWS, dvz_color_rgba(255, 0, 0, 255), -1));
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    in = observation.input;
    AT(in.cache_hit && in.prepare_samples == 0 && in.style_samples == AUTO_ROWS);
    AT(in.cold_bytes == 48 && facts.envelope_upload_bytes == 48 && facts.dispatches == 0);
    // The dirty style's CPU scan cannot be treated as a free cache-hit draw.
    row.style_sample = (0.75 * (AUTO_ROWS - 1) + 1) / AUTO_ROWS;
    AT(_auto_uniform(path, AUTO_ROWS, dvz_color_rgba(0, 255, 0, 255), -1));
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    AT(_auto_status(panel, path).reason == DVZ_PATH_LINE_REASON_BELOW_THRESHOLD);
    AT(observation.input.style_samples == AUTO_ROWS);
    AT(facts.stroke_upload_bytes == observation.input.stroke_upload_bytes);
    row.style_sample = 0;
    AT(_auto_emit(figure, &AUTO_KEY, &facts));

    const float* current = NULL;
    uint64_t count = 0;
    AT(_path_line_position(path, &current, &count) && count == AUTO_ROWS);
    vec3* positions = (vec3*)dvz_malloc(AUTO_ROWS * sizeof(vec3));
    ANN(positions);
    dvz_memcpy(positions, AUTO_ROWS * sizeof(vec3), current, AUTO_ROWS * sizeof(vec3));
    positions[20][1] += .125f;
    AT(dvz_visual_set_data(path, "position", positions, AUTO_ROWS) == DVZ_OK);
    dvz_free(positions);
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    in = observation.input;
    AT(in.prepare_samples == AUTO_ROWS && in.style_samples == AUTO_ROWS);
    AT(in.cold_bytes == facts.envelope_upload_bytes && in.allocation_bytes == 0);
    AT(_path_line_position(path, &current, &count));
    vec3 changed = {current[3 * 20], current[3 * 20 + 1] + .125f, 0};
    AT(dvz_visual_set_data_range(path, "position", 20, &changed, 1) == DVZ_OK);
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    in = observation.input;
    AT(in.prepare_samples == 0 && in.style_samples == AUTO_ROWS);
    AT(in.cold_bytes == 12 + 2 * 256 && in.cold_bytes == facts.envelope_upload_bytes);

    // A real large-width allocation remains retained after narrowing. Current S alone cannot
    // qualify a reset that would recreate the larger buffers.
    AT(_auto_uniform(path, AUTO_ROWS, (DvzColor){0}, 100));
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    uint64_t capacity = observation.input.capacity;
    AT(observation.input.allocation_bytes == facts.envelope_allocation_bytes);
    AT(_auto_uniform(path, AUTO_ROWS, (DvzColor){0}, 2));
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    AT(observation.input.capacity == capacity && observation.input.slots < capacity);
    AT(_scene_runtime_emitter_reset(scene));
    row.max_capacity = capacity - 1;
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    AT(_auto_status(panel, path).reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);
    AT(_auto_status(panel, path).reason_detail[1] == 8);
    AT(observation.input.allocation_bytes > 0);
    row.max_capacity = UINT64_MAX;
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    // Width 4 crosses an integer clip-column boundary from width 2. Width 3 keeps the
    // same rounded domain and legitimately reuses compute results, uploading style only.
    // A failed changed-view candidate exposes attempted facts, not a successful receipt.
    AT(_auto_uniform(path, AUTO_ROWS, (DvzColor){0}, 4));
    uint64_t serial = _auto_status(panel, path).emit_serial;
    AT(_auto_emit_fails_on(suite, figure, "envelope_params"));
    AT(!observation.input.cache_hit && observation.input.cold_bytes >= 2 * 256);
    AT(_auto_status(panel, path).emit_serial == serial);
    AT(_auto_emit(figure, &AUTO_KEY, &facts));
    AT(!observation.input.cache_hit && facts.dispatches > 0);
    AT(observation.input.cold_bytes == facts.envelope_upload_bytes);
    scene->test.auto_observe = NULL;
    scene->test.auto_observe_data = NULL;
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check which edits invalidate the reused results: a source range update, a width change
 * (wider reach, other view) and a target resize recompute, so a cost paid only on a changed
 * view leaves ENVELOPE; a colour change rewrites the style rows and keeps the results.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_auto_invalidation(TstContext* suite, const TstCase* item)
{
    AT(_auto_observed_costs(suite) == 0);
    ANN(suite);
    (void)item;
    DvzScene* scene = NULL;
    DvzFigure* figure = NULL;
    DvzPanel* panel = NULL;
    DvzVisual* path = _auto_setup(&scene, &figure, &panel);
    AT(path != NULL);
    DvzPathAutoProfile row = _auto_profile();
    _auto_install(scene, &row, 1);
    const double g = (double)_path_line_stroked_segments(path);
    const double changed = nextafter(0.75 * g, INFINITY);
    AutoFacts f = {0};
    DvzPathLineStatus s = {0};

    for (uint32_t edit = 0; edit < 4; edit++)
    {
        row.view_fixed = 0.0;
        AT(_auto_emit(figure, &AUTO_KEY, &f));
        AT(_auto_is_envelope((s = _auto_status(panel, path), &s), &f));
        row.view_fixed = changed;
        AT(_auto_emit(figure, &AUTO_KEY, &f));
        AT(_auto_is_envelope((s = _auto_status(panel, path), &s), &f) && f.dispatches == 0);
        uint32_t target = 0;
        bool invalidates = true;
        if (edit == 0)
        {
            const float* current = NULL;
            uint64_t count = 0;
            AT(_path_line_position(path, &current, &count) && count == AUTO_ROWS);
            vec3 r = {current[3 * 20], current[3 * 20 + 1] + 0.1f, 0.0f};
            AT(dvz_visual_set_data_range(path, "position", 20, &r, 1) == DVZ_OK);
        }
        else if (edit == 1)
        {
            AT(_auto_uniform(path, AUTO_ROWS, (DvzColor){0}, 3.0f + (float)edit));
        }
        else if (edit == 2)
        {
            target = AUTO_W + 8u;
        }
        else
        {
            AT(_auto_uniform(path, AUTO_ROWS, dvz_color_rgba(255, 0, 0, 255), -1.0f));
            invalidates = false;
        }
        AT(_auto_emit_target(figure, &AUTO_KEY, target, &f));
        s = _auto_status(panel, path);
        if (invalidates)
        {
            AT(_auto_is_stroked(&s, &f, DVZ_PATH_LINE_REASON_BELOW_THRESHOLD));
        }
        else
        {
            AT(_auto_is_envelope(&s, &f) && f.dispatches == 0 && f.style_writes == 1);
        }
    }

    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Eligibility and output                                                                       */
/*************************************************************************************************/

/**
 * Check that every data-driven ineligibility draws STROKED with its reason under the most
 * favorable row, with no REQUEST_FAILED and no error, and that many two-row runs hit the hard
 * output rule.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_auto_ineligible(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const DvzPathLineReason expected[] = {
        DVZ_PATH_LINE_REASON_NON_UNIFORM_STYLE, DVZ_PATH_LINE_REASON_NOT_OPAQUE,
        DVZ_PATH_LINE_REASON_NON_PLANAR_Z,      DVZ_PATH_LINE_REASON_NON_MONOTONE_X,
        DVZ_PATH_LINE_REASON_NO_FINITE_RUNS,    DVZ_PATH_LINE_REASON_SINGLETON_RUNS,
        DVZ_PATH_LINE_REASON_ENDPOINT_GAPS,     DVZ_PATH_LINE_REASON_CLOSED_SUBPATH,
        DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER,
    };
    const uint32_t cases = sizeof(expected) / sizeof(expected[0]);
    for (uint32_t c = 0; c < cases; c++)
    {
        DvzScene* scene = NULL;
        DvzFigure* figure = NULL;
        DvzPanel* panel = NULL;
        DvzVisual* path = _auto_setup(&scene, &figure, &panel);
        AT(path != NULL);
        DvzPathAutoProfile row = _auto_profile();
        _auto_install(scene, &row, 1);
        const float nan = NAN;
        const float* current = NULL;
        uint64_t count = 0;
        AT(_path_line_position(path, &current, &count) && count == AUTO_ROWS);
        vec3* pos = (vec3*)dvz_calloc(AUTO_ROWS, sizeof(vec3));
        AT(pos != NULL);
        dvz_memcpy(pos, AUTO_ROWS * sizeof(vec3), current, AUTO_ROWS * sizeof(vec3));
        uint32_t* lengths = NULL;
        switch (expected[c])
        {
        case DVZ_PATH_LINE_REASON_NON_UNIFORM_STYLE:
        {
            DvzColor red = dvz_color_rgba(255, 0, 0, 255);
            AT(dvz_visual_set_data_range(path, "color", 3, &red, 1) == DVZ_OK);
            break;
        }
        case DVZ_PATH_LINE_REASON_NOT_OPAQUE:
            AT(_auto_uniform(path, AUTO_ROWS, dvz_color_rgba(255, 255, 255, 128), -1.0f));
            break;
        case DVZ_PATH_LINE_REASON_NON_PLANAR_Z:
            pos[7][2] = 0.25f;
            break;
        case DVZ_PATH_LINE_REASON_NON_MONOTONE_X:
            pos[7][0] = pos[9][0];
            break;
        case DVZ_PATH_LINE_REASON_NO_FINITE_RUNS:
            // Only isolated finite rows: no run of two rows.
            for (uint32_t i = 1; i < AUTO_ROWS; i += 2)
                pos[i][1] = nan;
            break;
        case DVZ_PATH_LINE_REASON_SINGLETON_RUNS:
            // Row 0 alone, then one long run.
            pos[1][1] = nan;
            break;
        case DVZ_PATH_LINE_REASON_ENDPOINT_GAPS:
            AT(dvz_path_set_endpoint_gaps(path, 2.0f, 0.0f) == DVZ_OK);
            break;
        case DVZ_PATH_LINE_REASON_CLOSED_SUBPATH:
            dvz_memcpy(pos[AUTO_ROWS - 1], sizeof(vec3), pos[0], sizeof(vec3));
            break;
        default:
            // Two-row runs: one segment each, and at least one slot each.
            lengths = (uint32_t*)dvz_calloc(AUTO_ROWS / 2, sizeof(uint32_t));
            AT(lengths != NULL);
            for (uint32_t i = 0; i < AUTO_ROWS / 2; i++)
                lengths[i] = 2;
            AT(dvz_path_set_subpaths(path, AUTO_ROWS / 2, lengths) == DVZ_OK);
            dvz_free(lengths);
            break;
        }
        AT(dvz_visual_set_data(path, "position", pos, AUTO_ROWS) == DVZ_OK);
        dvz_free(pos);
        AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_AUTO);

        AutoFacts f = {0};
        AT(_auto_emit(figure, &AUTO_KEY, &f));
        DvzPathLineStatus s = _auto_status(panel, path);
        AT(_auto_is_stroked(&s, &f, expected[c]));
        AT(!_path_envelope_query_active(panel, path));
        if (expected[c] == DVZ_PATH_LINE_REASON_OUTPUT_NOT_SMALLER)
        {
            AT(s.reason_detail[1] == AUTO_ROWS / 2 && s.submitted_segments == AUTO_ROWS / 2);
            AT(s.reason_detail[0] >= s.reason_detail[1] && s.reason_detail[0] % 4 == 0);
            AT((s.status_flags & DVZ_PATH_LINE_STATUS_SPAN_KNOWN) != 0);
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/*************************************************************************************************/
/*  Density warning                                                                              */
/*************************************************************************************************/

/**
 * Check the once-per-visual density warning: none below the measured boundary or without a
 * verified scope, none consumed by a failed emission, one at the boundary across attachments,
 * and none again across an emitter reset or another figure; never for ENVELOPE or THIN.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_auto_warning(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, AUTO_W, AUTO_H, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzPanel* second = dvz_panel_full(figure);
    DvzVisual* dense = dvz_path(scene, 0);
    DvzVisual* env = dvz_path(scene, 0);
    DvzVisual* thin = dvz_path(scene, 0);
    AT(panel != NULL && second != NULL && dense != NULL && env != NULL && thin != NULL);
    const DvzColor white = dvz_color_rgba(255, 255, 255, 255);
    AT(_auto_fill(dense, AUTO_ROWS, white, 2.0f));
    AT(_auto_fill(env, AUTO_ROWS, white, 2.0f));
    AT(_auto_fill(thin, AUTO_ROWS, white, 2.0f));
    AT(dvz_panel_add_visual(panel, dense, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, thin, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, env, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(env, DVZ_PATH_LINE_AUTO) == DVZ_OK);
    AT(dvz_path_set_line_mode(thin, DVZ_PATH_LINE_THIN) == DVZ_OK);
    DvzPathAutoProfile row = _auto_profile();
    _auto_install(scene, &row, 1);
    const DvzPathLineState* line = &_visual_family_state(dense)->path.line;
    bool ok = false;

    // Just below the boundary: 4096 samples over 32 columns is 128 per column.
    row.t_warn = 128.0 + 1.0 / 64.0;
    AT(!_auto_emit_warns(suite, figure, &AUTO_KEY, &ok) && ok);
    DvzPathLineStatus s = _auto_status(panel, dense);
    AT(s.columns == AUTO_W && s.submitted_samples == AUTO_ROWS);
    AT(!line->density_warned && (s.status_flags & DVZ_PATH_LINE_STATUS_DENSITY_WARNED) == 0);

    // A row outside its submitted-work domain must not consume the warning latch.
    row.t_warn = 128.0;
    row.max_segments = 1000;
    AT(!_auto_emit_warns(suite, figure, &AUTO_KEY, &ok) && ok);
    AT(!line->density_warned);
    AT((_auto_status(panel, dense).status_flags & DVZ_PATH_LINE_STATUS_DENSITY_WARNED) == 0);
    AT(_auto_status(panel, env).reason == DVZ_PATH_LINE_REASON_UNCALIBRATED);
    row.max_segments = UINT64_C(1) << 40;

    // At the boundary, but no verified scope: no row, no warning.
    row.t_warn = 128.0;
    AT(!_auto_emit_warns(suite, figure, NULL, &ok) && ok);
    AT(!line->density_warned);

    // At the boundary in a failed emission: staged, never latched.
    AT(_auto_emit_fails_on(suite, figure, "envelope_params"));
    AT(!line->density_warned && line->warn_attempt != 0);
    AT((_auto_status(panel, dense).status_flags & DVZ_PATH_LINE_STATUS_DENSITY_WARNED) == 0);

    // The retry latches and logs it once, for both attachments of the commit.
    AT(dvz_panel_add_visual(second, dense, NULL) == DVZ_OK);
    AT(_auto_emit_warns(suite, figure, &AUTO_KEY, &ok) && ok);
    AT(line->density_warned && line->warn_attempt == 0);
    AT((_auto_status(panel, dense).status_flags & DVZ_PATH_LINE_STATUS_DENSITY_WARNED) != 0);
    AT((_auto_status(second, dense).status_flags & DVZ_PATH_LINE_STATUS_DENSITY_WARNED) != 0);
    // ENVELOPE and THIN at the same density never warn.
    s = _auto_status(panel, env);
    AT(s.effective == DVZ_PATH_LINE_ENVELOPE);
    AT((s.status_flags & DVZ_PATH_LINE_STATUS_DENSITY_WARNED) == 0);
    AT(!_visual_family_state(env)->path.line.density_warned);
    s = _auto_status(panel, thin);
    AT(s.effective == DVZ_PATH_LINE_THIN);
    AT(!_visual_family_state(thin)->path.line.density_warned);

    // Once per visual lifetime: not again after an emitter reset or in another figure.
    AT(!_auto_emit_warns(suite, figure, &AUTO_KEY, &ok) && ok);
    AT(_scene_runtime_emitter_reset(scene));
    AT(!_auto_emit_warns(suite, figure, &AUTO_KEY, &ok) && ok);
    DvzFigure* other = dvz_figure(scene, AUTO_W, AUTO_H, 0);
    DvzPanel* other_panel = other != NULL ? dvz_panel_full(other) : NULL;
    AT(other_panel != NULL && dvz_panel_add_visual(other_panel, dense, NULL) == DVZ_OK);
    AT(!_auto_emit_warns(suite, other, &AUTO_KEY, &ok) && ok);
    s = _auto_status(other_panel, dense);
    AT((s.status_flags & DVZ_PATH_LINE_STATUS_DENSITY_WARNED) != 0);

    // An AUTO path drawn STROKED at the boundary warns once too.
    row.draw_fixed = 1e9;
    AT(_auto_emit_warns(suite, figure, &AUTO_KEY, &ok) && ok);
    s = _auto_status(panel, env);
    AT(s.effective == DVZ_PATH_LINE_STROKED && s.reason == DVZ_PATH_LINE_REASON_BELOW_THRESHOLD);
    AT((s.status_flags & DVZ_PATH_LINE_STATUS_DENSITY_WARNED) != 0);
    AT(!_auto_emit_warns(suite, figure, &AUTO_KEY, &ok) && ok);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Cold shared uploads use one conservative policy for current queries and every draw order.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_auto_cold_sharing(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t reverse = 0; reverse < 2; reverse++)
    {
        for (uint32_t scenario = 0; scenario < 3; scenario++)
        {
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, 128, AUTO_H, 0);
            ANN(scene);
            ANN(figure);
            DvzPanelDesc narrow = {0, 0, .125f, 1};
            DvzPanelDesc wide = {.125f, 0, .5f, 1};
            DvzPanel* first = dvz_panel(figure, reverse ? &wide : &narrow);
            DvzPanel* second = dvz_panel(figure, reverse ? &narrow : &wide);
            DvzPanel* a = reverse ? second : first;
            DvzPanel* b = reverse ? first : second;
            DvzVisual* path = dvz_path(scene, 0);
            AT(a != NULL && b != NULL && path != NULL);
            AT(_auto_fill(path, AUTO_ROWS, dvz_color_rgba(255, 255, 255, 255), 2));
            AT(dvz_panel_add_visual(a, path, NULL) == DVZ_OK);
            AT(dvz_panel_add_visual(b, path, NULL) == DVZ_OK);
            AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) == DVZ_OK);
            DvzPathAutoProfile row = _auto_profile();
            row.draw_fixed = 1e9;
            _auto_install(scene, &row, 1);
            AutoFacts facts = {0};
            AT(_auto_emit(figure, &AUTO_KEY, &facts));
            AT(facts.envelope_draws == 0 && facts.indexed_draws == 2);
            AT(_auto_status(a, path).effective == DVZ_PATH_LINE_STROKED);
            AT(_auto_status(b, path).effective == DVZ_PATH_LINE_STROKED);

            // 4095 submitted segments set the ENTER budget to 2047.5 cost units. The pending
            // position/run upload costs 1800. Narrow-domain instances fit the remaining budget;
            // wide-domain instances do not. Sharing a later physical upload cannot change that
            // per-attachment pricing policy or expose a different query representation.
            row.draw_fixed = 0;
            row.draw_instance = 1;
            row.upload_byte = 1800.0 / (12.0 * AUTO_ROWS + 8.0 + 48.0 + 2.0 * 256.0);
            if (scenario == 2)
                AT(_scene_runtime_emitter_reset(scene));
            AT(_path_envelope_query_active(a, path));
            AT(!_path_envelope_query_active(b, path));
            if (scenario == 1)
            {
                AT(_auto_emit_fails_on(suite, figure, "envelope_params"));
                AT(_path_envelope_query_active(a, path));
                AT(!_path_envelope_query_active(b, path));
                AT(_auto_status(a, path).effective == DVZ_PATH_LINE_STROKED);
                AT(_auto_status(b, path).effective == DVZ_PATH_LINE_STROKED);
            }
            AT(_auto_emit(figure, &AUTO_KEY, &facts));
            AT(_auto_status(a, path).effective == DVZ_PATH_LINE_ENVELOPE);
            AT(_auto_status(b, path).effective == DVZ_PATH_LINE_STROKED);
            AT(facts.envelope_draws == 1 && facts.indexed_draws == 1 && facts.dispatches > 0);
            // Once A's upload really commits, both next decisions legitimately see warm source.
            AT(_path_envelope_query_active(a, path));
            AT(_path_envelope_query_active(b, path));
            AT(_auto_emit(figure, &AUTO_KEY, &facts));
            AT(facts.envelope_draws == 2 && facts.indexed_draws == 0);
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}
