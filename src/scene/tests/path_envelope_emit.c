/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope emission tests                                                                 */
/*************************************************************************************************/

/*
 * CPU-side checks of the GPU envelope: setter contract, packet shape and pass order, compute
 * reuse and its invalidation, attachment fallback, range updates, payload failures and the query
 * blocker geometry. The GPU results themselves (instances, pixels, query hits) need a device.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "../query/internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/scene.h"
#include "helpers.h"
#include "path/envelope.h"
#include "path/line_mode.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/stroke/internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define ENV_TEST_ROWS 64u

/* Compute passes in DRP2 order, by shader key fragment. */
typedef enum
{
    ENV_TEST_PASS_NONE = 0,
    ENV_TEST_PASS_CLEAR,
    ENV_TEST_PASS_REDUCE,
    ENV_TEST_PASS_ARG,
    ENV_TEST_PASS_EMIT,
    ENV_TEST_PASS_RESOLVE,
} EnvTestPass;

typedef struct
{
    uint32_t dispatches;          /* envelope dispatches */
    EnvTestPass order[64];        /* envelope dispatches in stream order */
    uint32_t envelope_draws;      /* non-indexed draws of 6 vertices */
    uint32_t envelope_instances;  /* instance count of the last one */
    uint32_t indexed_draws;
} EnvTestFacts;



/**
 * Emit one figure with GLSL shaders at its logical size.
 *
 * @param figure the figure
 * @return the stream, or NULL on failure
 */
static DvzDrp2CommandStream* _env_test_emit(DvzFigure* figure)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = figure->width;
    cfg.target_height = figure->height;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    if (stream == NULL)
        for (uint32_t di = 0; di < dvz_diagnostic_report_count(&report); di++)
            log_warn("path envelope emission: %s", dvz_diagnostic_report_get(&report, di));
    return stream;
}



/**
 * Emit one figure while the first append of one named payload fails.
 *
 * @param suite the test suite, for the expected error
 * @param figure the figure
 * @param name the payload name
 * @return whether the emission failed on the injected append
 */
static bool _env_test_emit_fails_on(TstContext* suite, DvzFigure* figure, const char* name)
{
    DvzScene* scene = figure->scene;
    size_t size = sizeof(scene->test.fail_payload_name);
    if (strlen(name) >= size)
        return false;
    dvz_memcpy(scene->test.fail_payload_name, size, name, strlen(name) + 1);
    scene->test.fail_payload_skip = 0;
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream = _env_test_emit(figure);
    (void)tst_expect_error_end(suite);
    bool fired = scene->test.fail_payload_name[0] == '\0';
    scene->test.fail_payload_name[0] = '\0';
    if (stream != NULL)
    {
        _test_scene_stream_destroy(stream);
        return false;
    }
    return fired;
}



/**
 * Count the buffer writes whose resource label contains a fragment, and keep the last one.
 *
 * @param stream the stream
 * @param fragment label fragment, such as `_envelope_position`
 * @param out_offset output offset of the last match, or NULL
 * @param out_size output size of the last match, or NULL
 * @return the number of matching writes
 */
static uint32_t _env_test_writes(
    const DvzDrp2CommandStream* stream, const char* fragment, uint64_t* out_offset,
    uint64_t* out_size)
{
    uint32_t writes = 0;
    uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_WRITE_BUFFER)
            continue;
        const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
        if (label == NULL || strstr(label, fragment) == NULL)
            continue;
        writes++;
        if (out_offset != NULL)
            *out_offset = cmd->u.write_buffer.offset;
        if (out_size != NULL)
            *out_size = cmd->u.write_buffer.size;
    }
    return writes;
}



/**
 * Map one compute pipeline label to its envelope pass.
 *
 * @param label the pipeline label, or NULL
 * @return the pass, or NONE for any other pipeline
 */
static EnvTestPass _env_test_pass(const char* label)
{
    if (label == NULL || strstr(label, "path_envelope_") == NULL)
        return ENV_TEST_PASS_NONE;
    if (strstr(label, "path_envelope_clear_comp") != NULL)
        return ENV_TEST_PASS_CLEAR;
    if (strstr(label, "path_envelope_reduce_comp") != NULL)
        return ENV_TEST_PASS_REDUCE;
    if (strstr(label, "path_envelope_arg_comp") != NULL)
        return ENV_TEST_PASS_ARG;
    if (strstr(label, "path_envelope_emit_comp") != NULL)
        return ENV_TEST_PASS_EMIT;
    if (strstr(label, "path_envelope_resolve_comp") != NULL)
        return ENV_TEST_PASS_RESOLVE;
    return ENV_TEST_PASS_NONE;
}



/**
 * Collect the envelope dispatches and draws of one stream.
 *
 * @param stream the stream
 * @param out output facts
 */
static void _env_test_facts(const DvzDrp2CommandStream* stream, EnvTestFacts* out)
{
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    EnvTestPass active = ENV_TEST_PASS_NONE;
    uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL)
            continue;
        if (cmd->type == DVZ_DRP2_COMMAND_SET_PIPELINE)
            active = _env_test_pass(dvz_drp2_stream_label(stream, cmd->u.set_pipeline.pipeline_id));
        if (cmd->type == DVZ_DRP2_COMMAND_DISPATCH_WORKGROUPS && active != ENV_TEST_PASS_NONE)
        {
            if (out->dispatches < DVZ_ARRAY_COUNT(out->order))
                out->order[out->dispatches] = active;
            out->dispatches++;
        }
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW && cmd->u.draw.vertex_count == 6)
        {
            out->envelope_draws++;
            out->envelope_instances = cmd->u.draw.instance_count;
        }
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
            out->indexed_draws++;
    }
}



/**
 * Return whether the dispatches follow P0, P1 x W, P2 x W, P3, P4 x W.
 *
 * @param facts the stream facts
 * @param passes the expected pass count, 3W + 2
 * @return whether the order matches
 */
static bool _env_test_order(const EnvTestFacts* facts, uint64_t passes)
{
    if (passes < 2 || (passes - 2) % 3 != 0 || facts->dispatches != passes ||
        passes > DVZ_ARRAY_COUNT(facts->order))
        return false;
    uint32_t w = (uint32_t)((passes - 2) / 3);
    uint32_t k = 0;
    if (facts->order[k++] != ENV_TEST_PASS_CLEAR)
        return false;
    for (uint32_t i = 0; i < w; i++)
        if (facts->order[k++] != ENV_TEST_PASS_REDUCE)
            return false;
    for (uint32_t i = 0; i < w; i++)
        if (facts->order[k++] != ENV_TEST_PASS_ARG)
            return false;
    if (facts->order[k++] != ENV_TEST_PASS_EMIT)
        return false;
    for (uint32_t i = 0; i < w; i++)
        if (facts->order[k++] != ENV_TEST_PASS_RESOLVE)
            return false;
    return true;
}



/**
 * Fill a path with one x-monotone run, a uniform opaque colour and a uniform width.
 *
 * @param visual the path visual
 * @param n row count, at most ENV_TEST_ROWS
 * @param rgba the colour
 * @return whether the data was set
 */
static bool _env_test_fill(DvzVisual* visual, uint32_t n, DvzColor rgba)
{
    vec3 position[ENV_TEST_ROWS];
    DvzColor color[ENV_TEST_ROWS];
    float width[ENV_TEST_ROWS];
    if (n < 2 || n > ENV_TEST_ROWS)
        return false;
    for (uint32_t i = 0; i < n; i++)
    {
        position[i][0] = -0.9f + 1.8f * (float)i / (float)(n - 1);
        position[i][1] = 0.5f * sinf(0.3f * (float)i);
        position[i][2] = 0.0f;
        color[i] = rgba;
        width[i] = 4.0f;
    }
    return dvz_visual_set_data(visual, "position", position, n) == DVZ_OK &&
           dvz_visual_set_data(visual, "color", color, n) == DVZ_OK &&
           dvz_visual_set_data(visual, "line_width", width, n) == DVZ_OK;
}



/**
 * Return the committed status entry of a path's single attachment in one panel.
 *
 * @param panel the panel
 * @param visual the path visual
 * @return the entry, or NULL
 */
static const DvzPathLineAttachStatus* _env_test_entry(const DvzPanel* panel, DvzVisual* visual)
{
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == visual)
            return _path_line_status_find(
                &_visual_family_state(visual)->path.line, panel->visuals[i].attach_serial);
    return NULL;
}



/**
 * Return whether two series indices hold the same tables and counters.
 *
 * @param a first index
 * @param b second index
 * @return whether the indices are equal, instrumentation and conservative bounds aside
 */
static bool _env_test_index_equal(const DvzPathSeriesIndex* a, const DvzPathSeriesIndex* b)
{
    if (a->point_count != b->point_count || a->finite_count != b->finite_count ||
        a->span_count != b->span_count || a->run_count != b->run_count ||
        a->singleton_count != b->singleton_count || a->up != b->up || a->down != b->down ||
        a->z_ref != b->z_ref || a->z_mismatch != b->z_mismatch)
        return false;
    for (uint64_t i = 0; i < a->span_count; i++)
        if (a->span_start[i] != b->span_start[i] || a->span_end[i] != b->span_end[i])
            return false;
    for (uint64_t i = 0; i < a->run_count; i++)
        if (a->run_start[i] != b->run_start[i] || a->run_end[i] != b->run_end[i])
            return false;
    return true;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Check the ENVELOPE setter: eligible series are accepted; ineligible ones and AUTO are refused
 * with the mode unchanged and nothing allocated.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_setter(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    const DvzColor white = dvz_color_rgba(255, 255, 255, 255);

    // Eligible: one x-monotone run with uniform opaque style.
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_env_test_fill(path, 16, white));
    DvzPathLineState* line = &_visual_family_state(path)->path.line;
    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_STROKED);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_ENVELOPE);
    AT(line->envelope != NULL);
    // AUTO keeps the envelope state of ENVELOPE.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) == DVZ_OK);
    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_AUTO);
    AT(line->envelope != NULL && line->envelope->index_valid);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_STROKED);

    // Non-uniform colour.
    DvzVisual* varied = dvz_path(scene, 0);
    ANN(varied);
    AT(_env_test_fill(varied, 16, white));
    DvzColor red = dvz_color_rgba(255, 0, 0, 255);
    AT(dvz_visual_set_data_range(varied, "color", 3, &red, 1) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_line_mode(varied, DVZ_PATH_LINE_ENVELOPE) == DVZ_ERROR);
    AT(dvz_path_line_mode(varied) == DVZ_PATH_LINE_STROKED);
    AT(_visual_family_state(varied)->path.line.envelope == NULL);

    // Translucent colour.
    DvzVisual* faint = dvz_path(scene, 0);
    ANN(faint);
    AT(_env_test_fill(faint, 16, dvz_color_rgba(255, 255, 255, 128)));
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_line_mode(faint, DVZ_PATH_LINE_ENVELOPE) == DVZ_ERROR);
    AT(_visual_family_state(faint)->path.line.envelope == NULL);

    // Not x-monotone.
    DvzVisual* folded = dvz_path(scene, 0);
    ANN(folded);
    AT(_env_test_fill(folded, 16, white));
    vec3 back = {-0.95f, 0.0f, 0.0f};
    AT(dvz_visual_set_data_range(folded, "position", 8, &back, 1) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_line_mode(folded, DVZ_PATH_LINE_ENVELOPE) == DVZ_ERROR);
    AT(_visual_family_state(folded)->path.line.envelope == NULL);

    // A rejected count mismatch preserves the previous valid rows and their eligibility.
    DvzVisual* short_color = dvz_path(scene, 0);
    ANN(short_color);
    AT(_env_test_fill(short_color, 16, white));
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_visual_set_data(short_color, "color", &white, 1) == DVZ_ERROR);
    AT(dvz_path_set_line_mode(short_color, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    AT(dvz_path_line_mode(short_color) == DVZ_PATH_LINE_ENVELOPE);

    // Missing colour rows cannot silently change representation when ENVELOPE is requested.
    DvzVisual* missing_color = dvz_path(scene, 0);
    ANN(missing_color);
    vec3 positions[2] = {{0.0f, 0.0f, 0.0f}, {0.5f, 0.1f, 0.0f}};
    float widths[2] = {2.0f, 2.0f};
    AT(dvz_visual_set_data(missing_color, "position", positions, 2) == DVZ_OK);
    AT(dvz_visual_set_data(missing_color, "line_width", widths, 2) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_line_mode(missing_color, DVZ_PATH_LINE_ENVELOPE) == DVZ_ERROR);
    AT(dvz_path_line_mode(missing_color) == DVZ_PATH_LINE_STROKED);
    AT(_visual_family_state(missing_color)->path.line.envelope == NULL);

    // Empty path.
    DvzVisual* empty = dvz_path(scene, 0);
    ANN(empty);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_line_mode(empty, DVZ_PATH_LINE_ENVELOPE) == DVZ_ERROR);
    AT(dvz_path_line_mode(empty) == DVZ_PATH_LINE_STROKED);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check the envelope packet: pass order, substituted draw, status, compute reuse, style-only
 * updates and recomputation on a fresh emitter.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_emit(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    const uint32_t n = ENV_TEST_ROWS;
    AT(_env_test_fill(path, n, dvz_color_rgba(255, 255, 255, 255)));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    // STROKED baseline.
    EnvTestFacts stroked = {0};
    DvzDrp2CommandStream* stream = _env_test_emit(figure);
    AT(stream != NULL);
    _env_test_facts(stream, &stroked);
    _test_scene_stream_destroy(stream);
    AT(stroked.dispatches == 0);
    AT(stroked.envelope_draws == 0);
    AT(stroked.indexed_draws >= 1);

    // First envelope frame: every upload, all passes in order, one instanced draw.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    EnvTestFacts facts = {0};
    _env_test_facts(stream, &facts);
    uint64_t offset = UINT64_MAX, size = 0;
    AT(_env_test_writes(stream, "_envelope_position", &offset, &size) == 1);
    AT(offset == 0 && size == 12u * n);
    AT(_env_test_writes(stream, "_envelope_runs", NULL, &size) == 1);
    AT(size == 8u);
    AT(_env_test_writes(stream, "_envelope_style", NULL, NULL) == 1);
    AT(_env_test_writes(stream, "_envelope_params_p", NULL, NULL) == 1);
    _test_scene_stream_destroy(stream);

    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.requested == DVZ_PATH_LINE_ENVELOPE);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(status.reason == DVZ_PATH_LINE_REASON_NONE);
    AT((status.status_flags & DVZ_PATH_LINE_STATUS_SPAN_KNOWN) != 0);
    AT((status.status_flags & DVZ_PATH_LINE_STATUS_REQUEST_FAILED) == 0);
    AT(status.span_samples == n);
    AT(status.span_runs == 1);
    AT(status.envelope_slots > 0);
    AT(status.submitted_instances == 4u * status.envelope_slots);
    AT(status.envelope_gpu_bytes > 0);
    AT(status.compute_passes >= 5);
    AT(_env_test_order(&facts, status.compute_passes));
    AT(facts.envelope_draws == 1);
    AT(facts.envelope_instances == status.submitted_instances);
    // The envelope draw replaces the stroked one.
    AT(facts.indexed_draws + 1 == stroked.indexed_draws);
    const DvzPathLineAttachStatus* entry = _env_test_entry(panel, path);
    AT(entry != NULL && entry->envelope_capacity > 0 && entry->query.valid);
    uint64_t serial = status.emit_serial;

    // Unchanged view and data: the committed instances are reused.
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    _env_test_facts(stream, &facts);
    AT(facts.dispatches == 0);
    AT(facts.envelope_draws == 1);
    AT(_env_test_writes(stream, "_envelope_", NULL, NULL) == 0);
    _test_scene_stream_destroy(stream);
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(status.compute_passes == 0);
    AT(status.emit_serial > serial);

    // A full refill, positions included, gives new data stamps, so the passes run again.
    AT(_env_test_fill(path, n, dvz_color_rgba(0, 128, 255, 255)));
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    _env_test_facts(stream, &facts);
    AT(_env_test_writes(stream, "_envelope_style", NULL, NULL) == 1);
    AT(facts.dispatches > 0);
    _test_scene_stream_destroy(stream);

    stream = _env_test_emit(figure);
    AT(stream != NULL);
    _env_test_facts(stream, &facts);
    AT(facts.dispatches == 0);
    _test_scene_stream_destroy(stream);

    DvzColor rows[ENV_TEST_ROWS];
    for (uint32_t i = 0; i < n; i++)
        rows[i] = dvz_color_rgba(255, 64, 0, 255);
    AT(dvz_visual_set_data(path, "color", rows, n) == DVZ_OK);
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    _env_test_facts(stream, &facts);
    AT(facts.dispatches == 0);
    AT(_env_test_writes(stream, "_envelope_style", NULL, NULL) == 1);
    AT(_env_test_writes(stream, "_envelope_position", NULL, NULL) == 0);
    _test_scene_stream_destroy(stream);

    // A fresh emitter holds no instances: everything is uploaded and computed again.
    AT(_scene_runtime_emitter_reset(scene));
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    _env_test_facts(stream, &facts);
    AT(_env_test_writes(stream, "_envelope_position", &offset, &size) == 1);
    AT(offset == 0 && size == 12u * n);
    _test_scene_stream_destroy(stream);
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.compute_passes >= 5);
    AT(_env_test_order(&facts, status.compute_passes));

    // Back to STROKED: the stroked draw returns and the envelope buffers are retired.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    _env_test_facts(stream, &facts);
    AT(facts.envelope_draws == 0 && facts.dispatches == 0);
    AT(facts.indexed_draws == stroked.indexed_draws);
    _test_scene_stream_destroy(stream);
    entry = _env_test_entry(panel, path);
    AT(entry != NULL && entry->envelope_capacity == 0);
    AT(!_path_envelope_query_active(panel, path));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check the per-attachment fallback: a series that becomes ineligible keeps its ENVELOPE request,
 * draws STROKED with the reason, and returns to ENVELOPE once eligible again.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_fallback(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    const DvzColor white = dvz_color_rgba(255, 255, 255, 255);
    AT(_env_test_fill(path, 32, white));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);

    DvzDrp2CommandStream* stream = _env_test_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    const DvzPathLineAttachStatus* entry = _env_test_entry(panel, path);
    AT(entry != NULL && entry->envelope_capacity > 0);

    // One translucent row: NOT_OPAQUE at planning, logged once, STROKED drawn.
    DvzColor faint = dvz_color_rgba(255, 255, 255, 100);
    AT(dvz_visual_set_data_range(path, "color", 5, &faint, 1) == DVZ_OK);
    EnvTestFacts facts = {0};
    tst_expect_error_begin(suite);
    stream = _env_test_emit(figure);
    (void)tst_expect_error_end(suite);
    AT(stream != NULL);
    _env_test_facts(stream, &facts);
    AT(facts.envelope_draws == 0 && facts.dispatches == 0);
    AT(facts.indexed_draws >= 1);
    _test_scene_stream_destroy(stream);

    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_ENVELOPE);
    AT(status.requested == DVZ_PATH_LINE_ENVELOPE);
    AT(status.effective == DVZ_PATH_LINE_STROKED);
    AT(status.reason == DVZ_PATH_LINE_REASON_NOT_OPAQUE);
    AT(status.reason_detail[0] == 100);
    AT((status.status_flags & DVZ_PATH_LINE_STATUS_REQUEST_FAILED) != 0);
    AT((status.status_flags & DVZ_PATH_LINE_STATUS_SPAN_KNOWN) == 0);
    entry = _env_test_entry(panel, path);
    AT(entry != NULL && entry->envelope_capacity == 0);
    AT(!_path_envelope_query_active(panel, path));

    // The same reason is not logged again.
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);

    // Eligible again: ENVELOPE resumes and recomputes.
    AT(dvz_visual_set_data_range(path, "color", 5, &white, 1) == DVZ_OK);
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    _env_test_facts(stream, &facts);
    AT(facts.envelope_draws == 1 && facts.dispatches >= 5);
    _test_scene_stream_destroy(stream);
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(_path_envelope_query_active(panel, path));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a position range update keeps the index equal to a full rebuild and uploads only
 * the changed rows.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_range_update(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    const uint32_t n = ENV_TEST_ROWS;
    AT(_env_test_fill(path, n, dvz_color_rgba(255, 255, 255, 255)));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    DvzDrp2CommandStream* stream = _env_test_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    DvzPathEnvelopeState* state = _visual_family_state(path)->path.line.envelope;
    AT(state != NULL);
    uint64_t rebuilds = state->index.rebuilds;

    // New y values for rows [10, 14): x order is kept, the index is updated in place.
    const float* current = NULL;
    uint64_t count = 0;
    AT(_path_line_position(path, &current, &count) && count == n);
    vec3 rows[4];
    for (uint32_t i = 0; i < 4; i++)
    {
        rows[i][0] = current[3 * (10 + i)];
        rows[i][1] = -0.25f + 0.1f * (float)i;
        rows[i][2] = 0.0f;
    }
    AT(dvz_visual_set_data_range(path, "position", 10, rows, 4) == DVZ_OK);
    AT(dvz_visual_set_data_range(path, "position", 12, &rows[2], 2) == DVZ_OK);

    stream = _env_test_emit(figure);
    AT(stream != NULL);
    uint64_t offset = 0, size = 0;
    // The two updates merge into one dirty range; the run table is unchanged.
    AT(_env_test_writes(stream, "_envelope_position", &offset, &size) == 1);
    AT(offset == 12u * 10 && size == 12u * 4);
    AT(_env_test_writes(stream, "_envelope_runs", NULL, NULL) == 0);
    EnvTestFacts facts = {0};
    _env_test_facts(stream, &facts);
    AT(facts.dispatches >= 5);
    _test_scene_stream_destroy(stream);
    AT(state->index.rebuilds == rebuilds);

    // A NaN row splits the run: one row uploaded, a new run table.
    vec3 gap = {NAN, 0.0f, 0.0f};
    AT(dvz_visual_set_data_range(path, "position", 30, &gap, 1) == DVZ_OK);
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    AT(_env_test_writes(stream, "_envelope_position", &offset, &size) == 1);
    AT(offset == 12u * 30 && size == 12u);
    AT(_env_test_writes(stream, "_envelope_runs", NULL, &size) == 1);
    AT(size == 16u);
    _test_scene_stream_destroy(stream);

    DvzPathSeriesIndex fresh = {0};
    AT(_path_line_position(path, &current, &count) && count == n);
    AT(_path_series_index_build(&fresh, current, count, NULL, 0));
    AT(_env_test_index_equal(&state->index, &fresh));
    AT(state->index.run_count == 2);
    _path_series_index_destroy(&fresh);

    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(status.span_samples == n);
    AT(status.span_runs == 2);

    // Nothing changed since: no position write and no pass.
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    AT(_env_test_writes(stream, "_envelope_position", NULL, NULL) == 0);
    _env_test_facts(stream, &facts);
    AT(facts.dispatches == 0);
    _test_scene_stream_destroy(stream);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a failed envelope payload append fails the emission without committing anything,
 * and that the next emission uploads and computes everything.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_payload_failures(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    const uint32_t n = 40;
    AT(_env_test_fill(path, n, dvz_color_rgba(255, 255, 255, 255)));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);

    const char* names[4] = {
        "envelope_position", "envelope_runs", "envelope_style", "envelope_params"};
    for (uint32_t i = 0; i < 4; i++)
    {
        AT(_env_test_emit_fails_on(suite, figure, names[i]));
        DvzPathLineStatus status = {0};
        AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
        AT(status.reason == DVZ_PATH_LINE_REASON_NOT_EMITTED);
        AT(status.emit_serial == 0);
        const DvzPathLineAttachStatus* entry = _env_test_entry(panel, path);
        AT(entry != NULL && entry->envelope_capacity == 0);
        AT(_visual_family_state(path)->path.line.envelope->gpu_position_stamp == 0);
    }

    DvzDrp2CommandStream* stream = _env_test_emit(figure);
    AT(stream != NULL);
    uint64_t offset = UINT64_MAX, size = 0;
    AT(_env_test_writes(stream, "_envelope_position", &offset, &size) == 1);
    AT(offset == 0 && size == 12u * n);
    AT(_env_test_writes(stream, "_envelope_runs", NULL, NULL) == 1);
    AT(_env_test_writes(stream, "_envelope_style", NULL, NULL) == 1);
    AT(_env_test_writes(stream, "_envelope_params_p", NULL, NULL) == 1);
    EnvTestFacts facts = {0};
    _env_test_facts(stream, &facts);
    _test_scene_stream_destroy(stream);
    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(_env_test_order(&facts, status.compute_passes));

    // A failure after a committed frame keeps the committed instances usable.
    vec3 row = {0.0f, 0.3f, 0.0f};
    const float* current = NULL;
    uint64_t count = 0;
    AT(_path_line_position(path, &current, &count) && count == n);
    row[0] = current[3 * 20];
    AT(dvz_visual_set_data_range(path, "position", 20, &row, 1) == DVZ_OK);
    AT(_env_test_emit_fails_on(suite, figure, "envelope_position"));
    stream = _env_test_emit(figure);
    AT(stream != NULL);
    AT(_env_test_writes(stream, "_envelope_position", &offset, &size) == 1);
    AT(offset == 12u * 20 && size == 12u);
    _env_test_facts(stream, &facts);
    AT(facts.dispatches >= 5);
    _test_scene_stream_destroy(stream);

    dvz_scene_destroy(scene);
    return 0;
}
