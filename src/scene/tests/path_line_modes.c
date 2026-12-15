/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path line-mode tests                                                                         */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "core/figure_emit_internal.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/scene.h"
#include "helpers.h"
#include "path/line_mode.h"
#include "stroke/derived_upload.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

typedef struct PathLinePipelineFact
{
    uint64_t id;
    uint32_t topology;
    uint32_t bindings;
} PathLinePipelineFact;



typedef struct PathLineStreamFacts
{
    uint32_t pipeline_count;
    PathLinePipelineFact pipelines[32];
    bool has_line_list_pipeline;
    bool has_triangle_list_pipeline;
    bool has_line_strip_pipeline;
    uint32_t line_list_binding_count;
    uint32_t draw_indexed_count;
    uint32_t max_index_count;
} PathLineStreamFacts;



/**
 * Collect the pipeline topologies and indexed draw counts of one emitted stream.
 *
 * @param stream the stream
 * @param out output facts
 */
static void _path_line_stream_facts(const DvzDrp2CommandStream* stream, PathLineStreamFacts* out)
{
    ANN(stream);
    ANN(out);
    // Keep pipeline semantics across frames: a correct emitter may reuse a realized pipeline.
    uint32_t pipeline_count = out->pipeline_count;
    PathLinePipelineFact pipelines[32] = {0};
    dvz_memcpy(pipelines, sizeof(pipelines), out->pipelines, sizeof(pipelines));
    dvz_memset(out, sizeof(PathLineStreamFacts), 0, sizeof(PathLineStreamFacts));
    out->pipeline_count = pipeline_count;
    dvz_memcpy(out->pipelines, sizeof(out->pipelines), pipelines, sizeof(pipelines));
    uint64_t active_pipeline = 0;
    uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL)
            continue;
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
        {
            uint32_t pi = 0;
            while (pi < out->pipeline_count && out->pipelines[pi].id != cmd->u.create_render_pipeline.id)
                pi++;
            ASSERT(pi < DVZ_ARRAY_COUNT(out->pipelines));
            if (pi == out->pipeline_count)
                out->pipeline_count++;
            out->pipelines[pi] = (PathLinePipelineFact){
                cmd->u.create_render_pipeline.id,
                cmd->u.create_render_pipeline.topology,
                cmd->u.create_render_pipeline.binding_count};
        }
        if (cmd->type == DVZ_DRP2_COMMAND_SET_PIPELINE)
            active_pipeline = cmd->u.set_pipeline.pipeline_id;
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
        {
            for (uint32_t pi = 0; pi < out->pipeline_count; pi++)
            {
                const PathLinePipelineFact* pipeline = &out->pipelines[pi];
                if (pipeline->id != active_pipeline)
                    continue;
                if (pipeline->topology == DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST)
                {
                    out->has_line_list_pipeline = true;
                    out->line_list_binding_count = pipeline->bindings;
                }
                out->has_triangle_list_pipeline |= pipeline->topology == DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                out->has_line_strip_pipeline |= pipeline->topology == DVZ_PRIMITIVE_TOPOLOGY_LINE_STRIP;
            }
            out->draw_indexed_count++;
            if (cmd->u.draw_indexed.index_count > out->max_index_count)
                out->max_index_count = cmd->u.draw_indexed.index_count;
        }
    }
}



/**
 * Return whether a string ends with a suffix.
 *
 * @param text the string, or NULL
 * @param suffix the suffix
 * @return whether `text` ends with `suffix`
 */
static bool _path_line_has_suffix(const char* text, const char* suffix)
{
    if (text == NULL)
        return false;
    size_t n = strlen(text);
    size_t m = strlen(suffix);
    return n >= m && strcmp(text + n - m, suffix) == 0;
}



/**
 * Count the buffer writes of one stream whose resource label ends with a suffix, and keep the
 * last one.
 *
 * @param stream the stream
 * @param suffix the resource label suffix, such as `_index`
 * @param out_data output data of the last matching write, or NULL
 * @param out_size output byte size of the last matching write, or NULL
 * @return the number of matching writes
 */
static uint32_t _path_line_buffer_writes(
    const DvzDrp2CommandStream* stream, const char* suffix, const void** out_data,
    uint64_t* out_size)
{
    ANN(stream);
    ANN(suffix);
    uint32_t writes = 0;
    if (out_data != NULL)
        *out_data = NULL;
    if (out_size != NULL)
        *out_size = 0;
    uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_WRITE_BUFFER)
            continue;
        const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
        if (!_path_line_has_suffix(label, suffix))
            continue;
        writes++;
        if (out_data != NULL)
            *out_data = cmd->u.write_buffer.data_raw;
        if (out_size != NULL)
            *out_size = cmd->u.write_buffer.size;
    }
    return writes;
}



/**
 * Count the index-buffer writes of one stream and keep the last one.
 *
 * Every test using it has a single path visual, so the `_index` resource is its index.
 *
 * @param stream the stream
 * @param out_data output data of the last index write, or NULL
 * @param out_size output byte size of the last index write
 * @return the number of index writes
 */
static uint32_t _path_line_index_writes(
    const DvzDrp2CommandStream* stream, const uint32_t** out_data, uint64_t* out_size)
{
    const void* data = NULL;
    uint32_t writes = _path_line_buffer_writes(stream, "_index", &data, out_size);
    if (out_data != NULL)
        *out_data = (const uint32_t*)data;
    return writes;
}



/**
 * Return whether a stream uploads exactly the expected thin index.
 *
 * @param stream the stream
 * @param expected the expected indices
 * @param count the expected index count
 * @return whether one index write carries `expected`
 */
static bool _path_line_stream_uploads_index(
    const DvzDrp2CommandStream* stream, const uint32_t* expected, uint32_t count)
{
    const uint32_t* data = NULL;
    uint64_t size = 0;
    if (_path_line_index_writes(stream, &data, &size) != 1 || data == NULL ||
        size != count * sizeof(uint32_t))
        return false;
    return memcmp(data, expected, count * sizeof(uint32_t)) == 0;
}



/**
 * Emit one figure with capabilities too small for its uploads, which fails in DRP2 emission
 * after the frame plan, including derived uploads, has been built.
 *
 * @param suite the test suite, for the expected error
 * @param figure the figure
 * @return whether the emission failed as intended
 */
static bool _path_line_emit_fails(TstContext* suite, DvzFigure* figure)
{
    DvzCapabilitySnapshot small_caps = dvz_capability_snapshot();
    small_caps.max_buffer_size = 8;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream(figure, &small_caps, &report);
    (void)tst_expect_error_end(suite);
    if (stream != NULL)
    {
        _test_scene_stream_destroy(stream);
        return false;
    }
    return true;
}



/**
 * Emit one figure with GLSL shaders and return the stream.
 *
 * @param figure the figure
 * @param report output diagnostics, initialized here
 * @return the stream, or NULL on failure
 */
static DvzDrp2CommandStream* _path_line_emit(DvzFigure* figure, DvzDiagnosticReport* report)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    dvz_diagnostic_report_init(report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = figure->width;
    cfg.target_height = figure->height;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, report, &cfg);
    if (stream == NULL)
        for (uint32_t di = 0; di < dvz_diagnostic_report_count(report); di++)
            log_warn("path line emission: %s", dvz_diagnostic_report_get(report, di));
    return stream;
}



/**
 * Fill a path with gaps and subpaths used by several tests.
 *
 * Rows: 0..2 finite (subpath 0), 3 finite xy with NaN z (gap), 4..5 finite, then subpath 1 with
 * rows 6..8 where row 7 has NaN x. Finite authored segments: (0,1) id 0, (1,2) id 1,
 * (4,5) id 4, nothing in subpath 1 because row 7 splits it into singletons.
 *
 * @param visual the path visual
 * @return whether the data was set
 */
static bool _path_line_fill_gappy(DvzVisual* visual)
{
    vec3 position[9] = {
        {-0.9f, 0.0f, 0.0f}, {-0.7f, 0.5f, 0.0f}, {-0.5f, -0.5f, 0.0f},
        {-0.3f, 0.2f, NAN},  {-0.1f, 0.1f, 0.0f}, {0.1f, -0.3f, 0.0f},
        {0.3f, 0.0f, 0.0f},  {NAN, 0.4f, 0.0f},   {0.7f, 0.0f, 0.0f},
    };
    DvzColor color[9];
    float width[9];
    for (uint32_t i = 0; i < 9; i++)
    {
        color[i] = dvz_color_rgba(255, 255, 255, 255);
        width[i] = 6.0f;
    }
    uint32_t lengths[2] = {6, 3};
    return dvz_visual_set_data(visual, "position", position, 9) == DVZ_OK &&
           dvz_visual_set_data(visual, "color", color, 9) == DVZ_OK &&
           dvz_visual_set_data(visual, "line_width", width, 9) == DVZ_OK &&
           dvz_path_set_subpaths(visual, 2, lengths) == DVZ_OK;
}



/**
 * Emit one figure while the append of one derived payload fails once.
 *
 * The scene test hook fails the (skip + 1)th append of the named payload, as if the frame plan
 * could not grow. The emission must fail, and the hook must have fired, so that the failure is
 * the intended one.
 *
 * @param suite the test suite, for the expected error
 * @param figure the figure
 * @param name the payload name, such as `index`
 * @param skip matching appends that succeed before the failing one
 * @return whether the emission failed on the injected append
 */
static bool _path_line_emit_fails_on_payload(
    TstContext* suite, DvzFigure* figure, const char* name, uint32_t skip)
{
    DvzScene* scene = figure->scene;
    size_t size = sizeof(scene->test.fail_payload_name);
    if (strlen(name) >= size)
        return false;
    dvz_memcpy(scene->test.fail_payload_name, size, name, strlen(name) + 1);
    scene->test.fail_payload_skip = skip;
    DvzDiagnosticReport report;
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    (void)tst_expect_error_end(suite);
    bool fired = scene->test.fail_payload_name[0] == '\0';
    scene->test.fail_payload_name[0] = '\0';
    scene->test.fail_payload_skip = 0;
    if (stream != NULL)
    {
        _test_scene_stream_destroy(stream);
        return false;
    }
    return fired;
}



/* Payload resources of one stroked-path bundle, as resource label suffixes. */
static const char* const PATH_LINE_STROKE_BUNDLE[9] = {
    "_position_start", "_position",   "_position_end",  "_position_next", "_color",
    "_line_width",     "_path_flags", "_path_distance", "_index",
};



/**
 * Return the smallest number of writes of any stroked-path bundle resource in one stream.
 *
 * @param stream the stream
 * @return how many complete bundles the stream writes at least
 */
static uint32_t _path_line_stroke_bundle_writes(const DvzDrp2CommandStream* stream)
{
    uint32_t least = UINT32_MAX;
    for (uint32_t i = 0; i < 9; i++)
    {
        uint32_t writes = _path_line_buffer_writes(stream, PATH_LINE_STROKE_BUNDLE[i], NULL, NULL);
        least = writes < least ? writes : least;
    }
    return least;
}



/* Floats per stroked-path vertex in `path_distance`: distance, start disk, end disk. */
#define PATH_LINE_VERTEX_DATA_FLOATS 9u



/* Four finite rows forming one stroked run. */
static const vec3 PATH_LINE_RUN[4] = {
    {-0.6f, -0.2f, 0.0f},
    {-0.2f, 0.3f, 0.0f},
    {0.2f, -0.3f, 0.0f},
    {0.6f, 0.2f, 0.0f},
};



/**
 * Fill a stroked path with the four rows of `PATH_LINE_RUN`, shifted along x.
 *
 * @param visual the path visual
 * @param dx the x shift
 * @return whether the data was set
 */
static bool _path_line_fill_run(DvzVisual* visual, float dx)
{
    vec3 position[4];
    DvzColor color[4];
    float width[4];
    for (uint32_t i = 0; i < 4; i++)
    {
        position[i][0] = PATH_LINE_RUN[i][0] + dx;
        position[i][1] = PATH_LINE_RUN[i][1];
        position[i][2] = PATH_LINE_RUN[i][2];
        color[i] = dvz_color_rgba(255, 255, 255, 255);
        width[i] = 6.0f;
    }
    return dvz_visual_set_data(visual, "position", position, 4) == DVZ_OK &&
           dvz_visual_set_data(visual, "color", color, 4) == DVZ_OK &&
           dvz_visual_set_data(visual, "line_width", width, 4) == DVZ_OK;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Check line-mode setter validation, the reserved modes and status lookup errors.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_line_mode_api(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzPanel* other = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 0.5f});
    ANN(other);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    DvzVisual* segment = dvz_segment(scene, 0);
    ANN(segment);

    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_STROKED);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    AT(!_visual_family_state(path)->path.line.thin.dirty);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_THIN);
    AT(_visual_family_state(path)->path.line.thin.dirty);
    AT(_visual_family_state(path)->path.gpu.dirty);

    // AUTO is valid for any path; an ineligible ENVELOPE request and invalid modes are rejected
    // without changing the request.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) == DVZ_OK);
    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_AUTO);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_path_set_line_mode(path, (DvzPathLineMode)42) == DVZ_ERROR);
    AT(dvz_path_line_mode(path) == DVZ_PATH_LINE_THIN);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_path_set_line_mode(segment, DVZ_PATH_LINE_THIN) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_path_set_line_mode(NULL, DVZ_PATH_LINE_THIN) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_path_line_mode(segment) == DVZ_PATH_LINE_STROKED);

    DvzPathLineStatus status = {0};
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_path_line_status(panel, path, &status) == DVZ_ERROR);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, segment, NULL) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_panel_path_line_status(panel, segment, &status) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_path_line_status(other, path, &status) == DVZ_ERROR);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_path_line_status(panel, path, NULL) == DVZ_ERROR);

    // Before the first emission: NOT_EMITTED, the request, zero counts.
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.struct_size == DVZ_STRUCT_SIZE(DvzPathLineStatus));
    AT(status.reason == DVZ_PATH_LINE_REASON_NOT_EMITTED);
    AT(status.requested == DVZ_PATH_LINE_THIN);
    AT(status.emit_serial == 0);
    AT(status.submitted_samples == 0);
    AT(status.status_flags == 0);

    // A second attachment in the same panel makes the lookup ambiguous.
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_path_line_status(panel, path, &status) == DVZ_ERROR);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check the finite-run scan: gaps, subpaths, singletons and authored segment IDs.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_thin_finite_scan(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    uint32_t pairs[32] = {0};
    uint32_t ids[16] = {0};
    DvzPathFiniteScan scan = {0};

    // Interior NaN y: no segment touches row 2.
    {
        float p[5 * 3] = {0, 0, 0, 1, 1, 0, 2, NAN, 0, 3, 3, 0, 4, 4, 0};
        AT(_path_finite_scan(p, 5, NULL, 0, pairs, ids, &scan));
        AT(scan.finite_segment_count == 2 && scan.run_count == 2);
        AT(pairs[0] == 0 && pairs[1] == 1 && pairs[2] == 3 && pairs[3] == 4);
        AT(ids[0] == 0 && ids[1] == 3);
        AT(scan.first_finite_row == 0);
    }
    // First, last and consecutive non-finite rows.
    {
        float p[8 * 3] = {NAN, 0, 0, 1, 1, 0, 2, 2, 0, INFINITY, 0, 0,
                          3,   NAN, 0, 5, 5, 0, 6, 6, 0, 7, -INFINITY, 0};
        AT(_path_finite_scan(p, 8, NULL, 0, pairs, ids, &scan));
        AT(scan.finite_segment_count == 2 && scan.run_count == 2);
        AT(pairs[0] == 1 && pairs[1] == 2 && pairs[2] == 5 && pairs[3] == 6);
        AT(ids[0] == 1 && ids[1] == 5);
        AT(scan.first_finite_row == 1);
    }
    // Finite x and y with a NaN z is a gap, as in stroked lowering.
    {
        float p[3 * 3] = {0, 0, 0, 1, 1, NAN, 2, 2, 0};
        AT(_path_finite_scan(p, 3, NULL, 0, pairs, ids, &scan));
        AT(scan.finite_segment_count == 0 && scan.run_count == 0);
    }
    // Subpaths are never connected; IDs follow the stroked authored numbering.
    {
        float p[7 * 3] = {0, 0, 0, 1, 1, 0, 2, 0, 0, 3, 1, 0, 4, 0, 0, 5, 1, 0, 6, 0, 0};
        uint32_t lengths[3] = {3, 1, 3};
        AT(_path_finite_scan(p, 7, lengths, 3, pairs, ids, &scan));
        AT(scan.finite_segment_count == 4 && scan.run_count == 2);
        AT(pairs[0] == 0 && pairs[1] == 1 && pairs[2] == 1 && pairs[3] == 2);
        AT(pairs[4] == 4 && pairs[5] == 5 && pairs[6] == 5 && pairs[7] == 6);
        AT(ids[0] == 0 && ids[1] == 1 && ids[2] == 2 && ids[3] == 3);
    }
    // Singleton finite rows between gaps draw nothing; duplicate x and spikes are kept.
    {
        float p[7 * 3] = {0, 0, 0, NAN, 0, 0, 2, 9, 0, NAN, 0, 0, 4, -9, 0, 4, 9, 0, 5, 0, 0};
        AT(_path_finite_scan(p, 7, NULL, 0, pairs, ids, &scan));
        AT(scan.finite_segment_count == 2 && scan.run_count == 1);
        AT(pairs[0] == 4 && pairs[1] == 5 && pairs[2] == 5 && pairs[3] == 6);
        AT(ids[0] == 4 && ids[1] == 5);
    }
    // Every row non-finite.
    {
        float p[2 * 3] = {NAN, NAN, NAN, NAN, NAN, NAN};
        AT(_path_finite_scan(p, 2, NULL, 0, pairs, ids, &scan));
        AT(scan.finite_segment_count == 0 && scan.first_finite_row == UINT64_MAX);
    }
    // Subpath lengths that do not cover the rows are rejected.
    {
        float p[3 * 3] = {0, 0, 0, 1, 1, 0, 2, 2, 0};
        uint32_t lengths[1] = {2};
        AT_EXPECTED_ERROR_STRICT(suite, !_path_finite_scan(p, 3, lengths, 1, pairs, ids, &scan));
    }
    return 0;
}



/**
 * Check thin emission: a LINE_LIST pipeline drawing one index pair per finite segment, and the
 * return to the stroked pipeline.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_thin_emit(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_gappy(path));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    DvzDiagnosticReport report;
    PathLineStreamFacts facts = {0};

    // Default STROKED with line_width: the stroked triangle pipeline.
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(dvz_diagnostic_report_count(&report) == 0);
    _path_line_stream_facts(stream, &facts);
    AT(facts.has_triangle_list_pipeline);
    AT(!facts.has_line_list_pipeline);
    _test_scene_stream_destroy(stream);

    // Requesting AUTO without a qualified profile keeps the already realized STROKED draw.
    // A representation request alone must not rebuild or re-upload unchanged source geometry.
    const uint64_t stroked_serial = _visual_family_state(path)->path.gpu.content_serial;
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) == DVZ_OK);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_visual_family_state(path)->path.gpu.content_serial == stroked_serial);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    _test_scene_stream_destroy(stream);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_visual_family_state(path)->path.gpu.content_serial == stroked_serial);
    _test_scene_stream_destroy(stream);

    // THIN ignores line_width and draws the three finite segments as a line list.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(dvz_diagnostic_report_count(&report) == 0);
    _path_line_stream_facts(stream, &facts);
    AT(facts.has_line_list_pipeline);
    AT(facts.line_list_binding_count == 2);
    AT(facts.max_index_count == 6);
    const DvzPathThinGpuCache* thin = &_visual_family_state(path)->path.line.thin;
    AT(thin->index_count == 6 && thin->segment_count == 3 && thin->run_count == 2);
    AT(thin->indices[0] == 0 && thin->indices[1] == 1);
    AT(thin->indices[2] == 1 && thin->indices[3] == 2);
    AT(thin->indices[4] == 4 && thin->indices[5] == 5);
    _test_scene_stream_destroy(stream);

    // An unchanged thin visual does not rebuild its index.
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(!_visual_family_state(path)->path.line.thin.dirty);
    _test_scene_stream_destroy(stream);

    // Back to STROKED: the stroked pipeline again.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(dvz_diagnostic_report_count(&report) == 0);
    _path_line_stream_facts(stream, &facts);
    AT(facts.has_triangle_list_pipeline);
    _test_scene_stream_destroy(stream);

    // THIN without line_width also draws a line list, never the legacy strip.
    DvzVisual* bare = dvz_path(scene, 0);
    ANN(bare);
    vec3 position[4] = {{-0.5f, 0, 0}, {0, 0.5f, 0}, {NAN, 0, 0}, {0.5f, 0, 0}};
    DvzColor color[4] = {{255, 0, 0, 255}, {255, 0, 0, 255}, {255, 0, 0, 255}, {255, 0, 0, 255}};
    AT(dvz_visual_set_data(bare, "position", position, 4) == DVZ_OK);
    AT(dvz_visual_set_data(bare, "color", color, 4) == DVZ_OK);
    AT(dvz_path_set_line_mode(bare, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, bare, NULL) == DVZ_OK);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _path_line_stream_facts(stream, &facts);
    AT(facts.has_line_list_pipeline);
    AT(!facts.has_line_strip_pipeline);
    AT(_visual_family_state(bare)->path.line.thin.index_count == 2);
    _test_scene_stream_destroy(stream);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check independent statuses of one visual in two panels and their commit points.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_line_status_two_panels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 200, 100, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.25f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.25f, 0.0f, 0.75f, 1.0f});
    ANN(left);
    ANN(right);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_gappy(path));
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(left, path, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(right, path, NULL) == DVZ_OK);

    DvzPathLineStatus a = {0};
    DvzPathLineStatus b = {0};
    AT(dvz_panel_path_line_status(left, path, &a) == DVZ_OK);
    AT(a.reason == DVZ_PATH_LINE_REASON_NOT_EMITTED);

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(dvz_panel_path_line_status(left, path, &a) == DVZ_OK);
    AT(dvz_panel_path_line_status(right, path, &b) == DVZ_OK);
    AT(a.reason == DVZ_PATH_LINE_REASON_NONE && b.reason == DVZ_PATH_LINE_REASON_NONE);
    AT(a.requested == DVZ_PATH_LINE_THIN && a.effective == DVZ_PATH_LINE_THIN);
    AT(a.emit_serial == 1 && b.emit_serial == 1);
    AT(a.submitted_samples == 9 && a.submitted_segments == 3 && a.submitted_runs == 2);
    AT(a.columns == 50 && b.columns == 150);
    AT(a.span_samples == 0 && a.envelope_slots == 0 && a.compute_passes == 0);
    AT((a.status_flags & DVZ_PATH_LINE_STATUS_SPAN_KNOWN) == 0);

    // A request change is not reported until the next successful emission.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    AT(dvz_panel_path_line_status(left, path, &a) == DVZ_OK);
    AT(a.requested == DVZ_PATH_LINE_THIN && a.emit_serial == 1);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(dvz_panel_path_line_status(left, path, &a) == DVZ_OK);
    AT(a.requested == DVZ_PATH_LINE_STROKED && a.effective == DVZ_PATH_LINE_STROKED);
    AT(a.emit_serial == 2);
    AT(a.submitted_segments == _visual_family_state(path)->path.gpu.segment_count);
    AT(a.submitted_segments > 0);

    // Detaching and re-attaching starts a fresh status.
    DvzVisual* other = dvz_path(scene, 0);
    ANN(other);
    AT(dvz_panel_add_visual(left, other, NULL) == DVZ_OK);
    AT(dvz_panel_path_line_status(left, other, &a) == DVZ_OK);
    AT(a.reason == DVZ_PATH_LINE_REASON_NOT_EMITTED);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that failed emissions keep the status and that an emitter reset is reported.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_line_status_failure_and_reset(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_gappy(path));
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    DvzPathLineStatus before = {0};
    AT(dvz_panel_path_line_status(panel, path, &before) == DVZ_OK);
    AT(before.emit_serial == 1 && before.effective == DVZ_PATH_LINE_THIN);

    // A DRP2 emission failure commits nothing.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    DvzCapabilitySnapshot small_caps = dvz_capability_snapshot();
    small_caps.max_buffer_size = 8;
    dvz_diagnostic_report_init(&report);
    tst_expect_error_begin(suite);
    stream = _test_scene_emit_stream(figure, &small_caps, &report);
    (void)tst_expect_error_end(suite);
    AT(stream == NULL);
    DvzPathLineStatus after = {0};
    AT(dvz_panel_path_line_status(panel, path, &after) == DVZ_OK);
    AT(memcmp(&before, &after, sizeof(DvzPathLineStatus)) == 0);

    // A thin index that cannot be rebuilt fails the emission instead of drawing stale rows.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    uint32_t bad_lengths[1] = {4};
    AT(dvz_path_set_subpaths(path, 1, bad_lengths) == DVZ_OK);
    tst_expect_error_begin(suite);
    stream = _path_line_emit(figure, &report);
    (void)tst_expect_error_end(suite);
    AT(stream == NULL);
    AT(_visual_family_state(path)->path.line.thin.index_count == 0);
    AT(dvz_panel_path_line_status(panel, path, &after) == DVZ_OK);
    AT(memcmp(&before, &after, sizeof(DvzPathLineStatus)) == 0);
    AT(dvz_path_set_subpaths(path, 0, NULL) == DVZ_OK);

    // An emitter reset keeps the status, flags it, and the next commit clears the flag.
    AT(_scene_runtime_emitter_reset(scene));
    AT(dvz_panel_path_line_status(panel, path, &after) == DVZ_OK);
    AT(after.emit_serial == 1);
    AT((after.status_flags & DVZ_PATH_LINE_STATUS_GPU_STATE_DROPPED) != 0);
    AT(_visual_family_state(path)->path.line.thin.committed_serial == 0);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(dvz_panel_path_line_status(panel, path, &after) == DVZ_OK);
    AT(after.emit_serial == 2);
    AT((after.status_flags & DVZ_PATH_LINE_STATUS_GPU_STATE_DROPPED) == 0);
    // Without subpaths rows 5 and 6 join: four finite segments in two runs.
    AT(after.submitted_segments == 4);
    AT(after.submitted_runs == 2);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a failed first emission does not consume the thin index upload.
 *
 * The failed attempt builds and stages the index, then DRP2 emission fails on a capability
 * limit. The retry, with unchanged data, must upload the same index again.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_thin_upload_retry_first(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_gappy(path));
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    const DvzPathThinGpuCache* thin = &_visual_family_state(path)->path.line.thin;

    AT(_path_line_emit_fails(suite, figure));
    // The failed attempt did build and stage the index, so the scenario is the intended one.
    AT(thin->index_count == 6 && thin->content_serial != 0 && thin->staged_attempt != 0);
    AT(thin->committed_serial == 0);
    AT(_scene_figure_has_pending_render_work(figure));

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    const uint32_t expected[6] = {0, 1, 1, 2, 4, 5};
    AT(_path_line_stream_uploads_index(stream, expected, 6));
    PathLineStreamFacts facts = {0};
    _path_line_stream_facts(stream, &facts);
    AT(facts.max_index_count == 6);
    _test_scene_stream_destroy(stream);
    AT(thin->committed_serial == thin->content_serial);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Settled: the next emission does not upload the index again.
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_index_writes(stream, NULL, NULL) == 0);
    _test_scene_stream_destroy(stream);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a failed update does not leave a stale GPU index against new positions.
 *
 * The update moves the finite runs but keeps three finite segments, so only the index content
 * changes. A failed attempt rebuilds the index; the retry must still upload it.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_thin_upload_retry_changed_gaps(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_gappy(path));
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    const DvzPathThinGpuCache* thin = &_visual_family_state(path)->path.line.thin;

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    const uint32_t before[6] = {0, 1, 1, 2, 4, 5};
    AT(_path_line_stream_uploads_index(stream, before, 6));
    _test_scene_stream_destroy(stream);

    // Row 1 becomes a gap and row 3 finite: segments (2,3), (3,4), (4,5); still three.
    vec3 position[9] = {
        {-0.9f, 0.0f, 0.0f}, {-0.7f, NAN, 0.0f},  {-0.5f, -0.5f, 0.0f},
        {-0.3f, 0.2f, 0.0f}, {-0.1f, 0.1f, 0.0f}, {0.1f, -0.3f, 0.0f},
        {0.3f, 0.0f, 0.0f},  {NAN, 0.4f, 0.0f},   {0.7f, 0.0f, 0.0f},
    };
    AT(dvz_visual_set_data(path, "position", position, 9) == DVZ_OK);
    AT(_scene_figure_has_pending_render_work(figure));
    uint64_t committed = thin->committed_serial;
    AT(_path_line_emit_fails(suite, figure));
    AT(thin->segment_count == 3 && thin->content_serial != committed);
    AT(thin->committed_serial == committed);
    AT(_scene_figure_has_pending_render_work(figure));

    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    const uint32_t after[6] = {2, 3, 3, 4, 4, 5};
    AT(_path_line_stream_uploads_index(stream, after, 6));
    _test_scene_stream_destroy(stream);
    AT(thin->committed_serial == thin->content_serial);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check thin index uploads across emitter generations and attachments.
 *
 * An emitter reset drops the committed index. A failed attempt with the new emitter must not
 * consume it, and one attempt uploads it once even when two panels draw the visual.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_thin_upload_emitter_reset(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 64, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(left);
    ANN(right);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_gappy(path));
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(left, path, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(right, path, NULL) == DVZ_OK);
    const DvzPathThinGpuCache* thin = &_visual_family_state(path)->path.line.thin;
    const uint32_t expected[6] = {0, 1, 1, 2, 4, 5};

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    // Two attachments, one index write.
    AT(_path_line_stream_uploads_index(stream, expected, 6));
    _test_scene_stream_destroy(stream);
    uint64_t content = thin->content_serial;
    AT(!_scene_figure_has_pending_render_work(figure));

    // A new emitter holds no index. The CPU indices stay valid and are not rebuilt.
    AT(_scene_runtime_emitter_reset(scene));
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_path_line_emit_fails(suite, figure));
    AT(thin->content_serial == content && thin->committed_serial == 0);

    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_stream_uploads_index(stream, expected, 6));
    _test_scene_stream_destroy(stream);
    AT(thin->content_serial == content && thin->committed_serial == content);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that pending render work follows the drawn representation.
 *
 * A settled thin figure has no pending work, even though its inactive stroke cache is dirty.
 * Stroke-only updates keep it settled; relevant updates and failed emissions make it pending.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_thin_pending_work(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_gappy(path));
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(_scene_figure_has_pending_render_work(figure));

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    // The stroke cache is still dirty from the mode change, but THIN does not draw it.
    AT(_visual_family_state(path)->path.gpu.dirty);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Endpoint gaps only affect the stroke: still settled.
    AT(dvz_path_set_endpoint_gaps(path, 2.0f, 2.0f) == DVZ_OK);
    AT(!_scene_figure_has_pending_render_work(figure));

    // New subpaths change the thin index: pending until a successful emission.
    uint32_t lengths[2] = {3, 6};
    AT(dvz_path_set_subpaths(path, 2, lengths) == DVZ_OK);
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_path_line_emit_fails(suite, figure));
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Back to STROKED: the stroke cache is drawn again, so its dirty state counts.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_visual_family_state(path)->path.gpu.dirty);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Attach one gappy thin path to a panel with explicit viewport and scissor selections.
 *
 * @param scene the scene
 * @param panel the panel
 * @param viewport the viewport selection
 * @param clip the scissor selection
 * @return the path, or NULL on failure
 */
static DvzVisual* _path_line_attach_rects(
    DvzScene* scene, DvzPanel* panel, DvzVisualViewportRect viewport, DvzVisualClipRect clip)
{
    DvzVisual* path = dvz_path(scene, 0);
    if (path == NULL || !_path_line_fill_gappy(path) ||
        dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) != DVZ_OK)
        return NULL;
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.viewport_rect = viewport;
    attach.clip_rect = clip;
    return dvz_panel_add_visual(panel, path, &attach) == DVZ_OK ? path : NULL;
}



/**
 * Return the committed column count of one attachment.
 *
 * @param panel the panel
 * @param visual the path
 * @return the columns, or UINT64_MAX when the status is missing or not emitted
 */
static uint64_t _path_line_columns(const DvzPanel* panel, const DvzVisual* visual)
{
    DvzPathLineStatus status = {0};
    if (dvz_panel_path_line_status(panel, visual, &status) != DVZ_OK ||
        status.reason != DVZ_PATH_LINE_REASON_NONE)
        return UINT64_MAX;
    return status.columns;
}



/**
 * Check that status columns follow each attachment's viewport and scissor.
 *
 * The right panel is 100 px wide with a 10 px left and 20 px right reserve, so its plot is
 * 70 px wide. Columns follow the plot or panel choice, the scissor, the device scale and a
 * figure resize.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_line_status_columns(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 200, 100, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(left);
    ANN(right);
    AT(dvz_panel_set_reserve(right, &(DvzPanelReserve){10.0f, 20.0f, 0.0f, 0.0f}) == DVZ_OK);

    DvzVisual* in_left =
        _path_line_attach_rects(scene, left, DVZ_VISUAL_VIEWPORT_AUTO, DVZ_VISUAL_CLIP_AUTO);
    DvzVisual* plot =
        _path_line_attach_rects(scene, right, DVZ_VISUAL_VIEWPORT_AUTO, DVZ_VISUAL_CLIP_AUTO);
    DvzVisual* whole =
        _path_line_attach_rects(scene, right, DVZ_VISUAL_VIEWPORT_PANEL, DVZ_VISUAL_CLIP_PANEL);
    DvzVisual* plot_in_panel =
        _path_line_attach_rects(scene, right, DVZ_VISUAL_VIEWPORT_PLOT, DVZ_VISUAL_CLIP_PANEL);
    DvzVisual* target_panel =
        _path_line_attach_rects(scene, right, DVZ_VISUAL_VIEWPORT_TARGET, DVZ_VISUAL_CLIP_PANEL);
    DvzVisual* target_plot =
        _path_line_attach_rects(scene, right, DVZ_VISUAL_VIEWPORT_TARGET, DVZ_VISUAL_CLIP_PLOT);
    ANN(in_left);
    ANN(plot);
    ANN(whole);
    ANN(plot_in_panel);
    ANN(target_panel);
    ANN(target_plot);

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_path_line_columns(left, in_left) == 100);
    AT(_path_line_columns(right, plot) == 70);
    AT(_path_line_columns(right, whole) == 100);
    AT(_path_line_columns(right, plot_in_panel) == 70);
    AT(_path_line_columns(right, target_panel) == 100);
    AT(_path_line_columns(right, target_plot) == 70);

    // A failed emission keeps the committed columns, even with a new device scale.
    DvzCapabilitySnapshot small_caps = dvz_capability_snapshot();
    small_caps.max_buffer_size = 8;
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.device_scale_x = 2.0f;
    cfg.device_scale_y = 2.0f;
    cfg.target_width = 400;
    cfg.target_height = 200;
    dvz_diagnostic_report_init(&report);
    tst_expect_error_begin(suite);
    stream = _test_scene_emit_stream_ex(figure, &small_caps, &report, &cfg);
    (void)tst_expect_error_end(suite);
    AT(stream == NULL);
    AT(_path_line_columns(right, plot) == 70);

    // Device scale 2: physical columns double.
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    dvz_diagnostic_report_init(&report);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_path_line_columns(left, in_left) == 200);
    AT(_path_line_columns(right, plot) == 140);
    AT(_path_line_columns(right, whole) == 200);
    AT(_path_line_columns(right, target_plot) == 140);

    // Resize at scale 1: the right panel is 200 px, its plot 170 px.
    AT(dvz_figure_resize(figure, 400, 100) == DVZ_OK);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_path_line_columns(left, in_left) == 200);
    AT(_path_line_columns(right, plot) == 170);
    AT(_path_line_columns(right, whole) == 200);
    AT(_path_line_columns(right, target_panel) == 200);
    AT(_path_line_columns(right, target_plot) == 170);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a thin index whose plan append fails is neither drawn stale nor committed.
 *
 * After a realized index, an update moves the finite runs but keeps three segments, so the new
 * index has the same byte size as the old one. The append of the new index then fails once.
 * The emission must fail without staging or committing it; the retry, with unchanged data,
 * must upload the new index from the same producer.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_thin_upload_append_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_gappy(path));
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    const DvzPathThinGpuCache* thin = &_visual_family_state(path)->path.line.thin;

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    const uint32_t old_index[6] = {0, 1, 1, 2, 4, 5};
    AT(_path_line_stream_uploads_index(stream, old_index, 6));
    _test_scene_stream_destroy(stream);
    DvzPathLineStatus before = {0};
    AT(dvz_panel_path_line_status(panel, path, &before) == DVZ_OK);
    uint64_t committed = thin->committed_serial;
    AT(committed != 0);

    // Row 1 becomes a gap and row 3 finite: segments (2,3), (3,4), (4,5); still three.
    vec3 position[9] = {
        {-0.9f, 0.0f, 0.0f}, {-0.7f, NAN, 0.0f},  {-0.5f, -0.5f, 0.0f},
        {-0.3f, 0.2f, 0.0f}, {-0.1f, 0.1f, 0.0f}, {0.1f, -0.3f, 0.0f},
        {0.3f, 0.0f, 0.0f},  {NAN, 0.4f, 0.0f},   {0.7f, 0.0f, 0.0f},
    };
    AT(dvz_visual_set_data(path, "position", position, 9) == DVZ_OK);
    AT(_path_line_emit_fails_on_payload(suite, figure, "index", 0));
    // The failed attempt rebuilt the index with the old byte size but never carried it.
    AT(thin->index_count == 6 && thin->segment_count == 3);
    AT(thin->content_serial != committed);
    AT(thin->committed_serial == committed);
    AT(thin->staged_attempt != scene->emit_attempt_serial);
    DvzPathLineStatus after = {0};
    AT(dvz_panel_path_line_status(panel, path, &after) == DVZ_OK);
    AT(memcmp(&before, &after, sizeof(DvzPathLineStatus)) == 0);
    AT(_scene_figure_has_pending_render_work(figure));

    uint64_t content = thin->content_serial;
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    const uint32_t new_index[6] = {2, 3, 3, 4, 4, 5};
    AT(_path_line_stream_uploads_index(stream, new_index, 6));
    _test_scene_stream_destroy(stream);
    AT(thin->content_serial == content && thin->committed_serial == content);
    AT(!_scene_figure_has_pending_render_work(figure));
    AT(dvz_panel_path_line_status(panel, path, &after) == DVZ_OK);
    AT(after.emit_serial == before.emit_serial + 1);
    AT(after.submitted_segments == 3);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a failed emission does not lose a stroked subpath split.
 *
 * One stroked run of four rows becomes subpaths {2, 2}: edges (0,1) and (2,3), without (1,2).
 * The failed attempt rebuilds the bundle; the retry must still upload it, so that the GPU
 * stroke matches the retained subpaths that status and queries use.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_stroke_subpath_retry(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_run(path, 0.0f));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    const DvzPathGpuCache* gpu = &_visual_family_state(path)->path.gpu;

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    uint64_t size = 0;
    AT(_path_line_buffer_writes(stream, "_index", NULL, &size) == 1);
    AT(size == 18 * sizeof(uint32_t));
    _test_scene_stream_destroy(stream);
    AT(gpu->segment_count == 3 && gpu->committed_serial == gpu->content_serial);
    AT(!_scene_figure_has_pending_render_work(figure));

    uint32_t lengths[2] = {2, 2};
    AT(dvz_path_set_subpaths(path, 2, lengths) == DVZ_OK);
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_path_line_emit_fails(suite, figure));
    // The failed attempt rebuilt the CPU bundle, but no emission uploaded it.
    AT(!gpu->dirty && gpu->segment_count == 2);
    AT(gpu->committed_serial != gpu->content_serial);
    AT(_scene_figure_has_pending_render_work(figure));

    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_stroke_bundle_writes(stream) == 1);
    AT(_path_line_buffer_writes(stream, "_index", NULL, &size) == 1);
    AT(size == 12 * sizeof(uint32_t));
    const void* data = NULL;
    AT(_path_line_buffer_writes(stream, "_position", &data, &size) == 1);
    AT(data != NULL && size == 8 * 3 * sizeof(float));
    const float* start = (const float*)data;
    AT(_path_line_buffer_writes(stream, "_position_end", &data, &size) == 1);
    AT(data != NULL && size == 8 * 3 * sizeof(float));
    const float* end = (const float*)data;
    // Segment 0 is edge (0,1) and segment 1 is edge (2,3): no edge joins rows 1 and 2.
    for (uint32_t v = 0; v < 4; v++)
    {
        AT(start[3 * v] == PATH_LINE_RUN[0][0] && end[3 * v] == PATH_LINE_RUN[1][0]);
        AT(start[3 * (4 + v)] == PATH_LINE_RUN[2][0] && end[3 * (4 + v)] == PATH_LINE_RUN[3][0]);
    }
    PathLineStreamFacts facts = {0};
    _path_line_stream_facts(stream, &facts);
    AT(facts.max_index_count == 12);
    _test_scene_stream_destroy(stream);
    AT(gpu->committed_serial == gpu->content_serial);
    AT(!_scene_figure_has_pending_render_work(figure));
    DvzPathLineStatus status = {0};
    AT(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK);
    AT(status.submitted_segments == 2 && status.submitted_runs == 2);

    // Settled: the next emission does not upload the bundle again.
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_buffer_writes(stream, "_index", NULL, NULL) == 0);
    _test_scene_stream_destroy(stream);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a failed emission does not lose a stroked endpoint-gap update.
 *
 * The disks are packed into every vertex of the run. After a failed attempt, the retry must
 * upload the new radii, which are the ones the CPU query geometry reads from the retained gaps.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_stroke_endpoint_gap_retry(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_run(path, 0.0f));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    const DvzPathGpuCache* gpu = &_visual_family_state(path)->path.gpu;

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    // A uniform width edit leaves every position, flag, index and gap unchanged.
    float widths[] = {7, 7, 7, 7};
    AT(dvz_visual_set_data(path, "stroke_width_px", widths, 4) == DVZ_OK);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_buffer_writes(stream, "_line_width", NULL, NULL) == 1);
    AT(_path_line_buffer_writes(stream, "_index", NULL, NULL) == 0);
    AT(_path_line_buffer_writes(stream, "_path_distance", NULL, NULL) == 0);
    AT(gpu->line_width[0] == 7 && gpu->line_width[5] == 7);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    float retry_widths[] = {9, 9, 9, 9};
    AT(dvz_visual_set_data(path, "stroke_width_px", retry_widths, 4) == DVZ_OK);
    AT(_path_line_emit_fails_on_payload(suite, figure, "line_width", 0));
    AT(_path_stroke_upload_uncommitted(path));
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_buffer_writes(stream, "_line_width", NULL, NULL) == 1);
    AT(_path_line_buffer_writes(stream, "_index", NULL, NULL) == 1);
    AT(gpu->line_width[0] == 9 && gpu->line_width[5] == 9);
    _test_scene_stream_destroy(stream);
    AT(!_path_stroke_upload_uncommitted(path));

    AT(dvz_path_set_endpoint_gaps(path, 3.0f, 5.0f) == DVZ_OK);
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_path_line_emit_fails(suite, figure));
    AT(gpu->committed_serial != gpu->content_serial);
    AT(_scene_figure_has_pending_render_work(figure));

    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    const void* data = NULL;
    uint64_t size = 0;
    AT(_path_line_buffer_writes(stream, "_path_distance", &data, &size) == 1);
    AT(data != NULL && size == 12 * PATH_LINE_VERTEX_DATA_FLOATS * sizeof(float));
    const float* disks = (const float*)data;
    const DvzPathState* state = &_visual_family_state(path)->path;
    for (uint32_t v = 0; v < 12; v++)
    {
        const float* vertex = &disks[PATH_LINE_VERTEX_DATA_FLOATS * v];
        // Start disk on row 0 and end disk on row 3, with the retained radii.
        AT(vertex[1] == PATH_LINE_RUN[0][0] && vertex[4] == state->gap_start_px);
        AT(vertex[5] == PATH_LINE_RUN[3][0] && vertex[8] == state->gap_end_px);
    }
    AT(state->gap_start_px == 3.0f && state->gap_end_px == 5.0f);
    _test_scene_stream_destroy(stream);
    AT(gpu->committed_serial == gpu->content_serial);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check stroked-bundle retries when one payload append fails.
 *
 * The path is drawn by two panels. A failure on the first, a middle (screen-space scaled) or
 * the last payload fails the emission and commits nothing; a second failure re-emits the
 * retained bundle without rebuilding it. Each retry uploads one complete bundle. Ordinary
 * dense-attribute updates and an emitter reset follow the same rule, and dirty attributes
 * build and upload the bundle once per attempt, not once per attachment.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_stroke_payload_failures(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 64, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(left);
    ANN(right);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_path_line_fill_run(path, 0.0f));
    AT(dvz_panel_add_visual(left, path, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(right, path, NULL) == DVZ_OK);
    const DvzPathGpuCache* gpu = &_visual_family_state(path)->path.gpu;

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    // Dirty attributes, two attachments: one bundle, built once, so the arrays the first
    // attachment's upload nodes point to stay in place.
    AT(_path_line_stroke_bundle_writes(stream) == 1);
    AT(_path_line_buffer_writes(stream, "_index", NULL, NULL) == 1);
    _test_scene_stream_destroy(stream);
    AT(gpu->committed_serial == gpu->content_serial);

    const char* failing[3] = {"position_start", "path_distance", "index"};
    for (uint32_t i = 0; i < 3; i++)
    {
        uint32_t lengths[2] = {2, 2};
        AT(dvz_path_set_subpaths(path, i % 2 == 0 ? 2 : 0, i % 2 == 0 ? lengths : NULL) == DVZ_OK);
        uint64_t committed = gpu->committed_serial;
        AT(_path_line_emit_fails_on_payload(suite, figure, failing[i], 0));
        uint64_t content = gpu->content_serial;
        AT(content != committed && gpu->committed_serial == committed);
        AT(gpu->staged_attempt != scene->emit_attempt_serial);
        AT(_scene_figure_has_pending_render_work(figure));

        // Unchanged content: the retained bundle is emitted again without a rebuild.
        AT(_path_line_emit_fails_on_payload(suite, figure, failing[i], 0));
        AT(gpu->content_serial == content && gpu->committed_serial == committed);

        stream = _path_line_emit(figure, &report);
        AT(stream != NULL);
        // Two attachments, one complete bundle.
        AT(_path_line_stroke_bundle_writes(stream) == 1);
        uint64_t size = 0;
        AT(_path_line_buffer_writes(stream, "_index", NULL, &size) == 1);
        AT(size == (i % 2 == 0 ? 12 : 18) * sizeof(uint32_t));
        _test_scene_stream_destroy(stream);
        AT(gpu->content_serial == content && gpu->committed_serial == content);
        AT(!_scene_figure_has_pending_render_work(figure));
    }

    // An ordinary dense update rebuilds from the dirty attributes, which a failure keeps.
    AT(_path_line_fill_run(path, 0.25f));
    AT(_path_line_emit_fails_on_payload(suite, figure, "path_flags", 0));
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_stroke_bundle_writes(stream) == 1);
    AT(_path_line_buffer_writes(stream, "_index", NULL, NULL) == 1);
    const void* data = NULL;
    AT(_path_line_buffer_writes(stream, "_position", &data, NULL) == 1 && data != NULL);
    AT(((const float*)data)[0] == PATH_LINE_RUN[0][0] + 0.25f);
    _test_scene_stream_destroy(stream);
    AT(gpu->committed_serial == gpu->content_serial);
    AT(!_scene_figure_has_pending_render_work(figure));

    // A new emitter holds no bundle; a failed attempt with it does not consume the upload.
    AT(_scene_runtime_emitter_reset(scene));
    AT(gpu->committed_serial == 0);
    AT(_scene_figure_has_pending_render_work(figure));
    AT(_path_line_emit_fails_on_payload(suite, figure, "index", 0));
    AT(gpu->committed_serial == 0);
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_stroke_bundle_writes(stream) == 1);
    _test_scene_stream_destroy(stream);
    AT(gpu->committed_serial == gpu->content_serial);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a bundle staged by a failed attempt is not committed.
 *
 * A stroked path appends and stages its bundle; a thin path drawn after it then fails to
 * append its index. Nothing may commit: the retry must upload both again.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_stroke_staged_then_failed(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* stroked = dvz_path(scene, 0);
    DvzVisual* thin_path = dvz_path(scene, 0);
    ANN(stroked);
    ANN(thin_path);
    AT(_path_line_fill_run(stroked, 0.0f));
    AT(_path_line_fill_gappy(thin_path));
    AT(dvz_path_set_line_mode(thin_path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, stroked, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, thin_path, NULL) == DVZ_OK);
    const DvzPathGpuCache* gpu = &_visual_family_state(stroked)->path.gpu;
    const DvzPathThinGpuCache* thin = &_visual_family_state(thin_path)->path.line.thin;

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(figure));

    uint32_t lengths[2] = {2, 2};
    AT(dvz_path_set_subpaths(stroked, 2, lengths) == DVZ_OK);
    uint32_t thin_lengths[2] = {3, 6};
    AT(dvz_path_set_subpaths(thin_path, 2, thin_lengths) == DVZ_OK);
    uint64_t stroke_committed = gpu->committed_serial;
    uint64_t thin_committed = thin->committed_serial;
    // The stroked bundle's index is the first index append, the thin index the second.
    AT(_path_line_emit_fails_on_payload(suite, figure, "index", 1));
    AT(gpu->staged_attempt == scene->emit_attempt_serial);
    AT(gpu->committed_serial == stroke_committed);
    AT(thin->staged_attempt != scene->emit_attempt_serial);
    AT(thin->committed_serial == thin_committed);
    AT(_scene_figure_has_pending_render_work(figure));

    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_buffer_writes(stream, "_index", NULL, NULL) == 2);
    AT(_path_line_buffer_writes(stream, "_path_distance", NULL, NULL) == 1);
    _test_scene_stream_destroy(stream);
    AT(gpu->committed_serial == gpu->content_serial);
    AT(thin->committed_serial == thin->content_serial);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that curved vectors, which share the stroked-path bundle, keep the same retry rule.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_stroke_vector_retry(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* visual = dvz_vector(scene, 0);
    ANN(visual);
    vec3 position[5] = {
        {-0.75f, -0.25f, 0.0f}, {-0.35f, 0.25f, 0.0f}, {0.0f, -0.1f, 0.0f},
        {0.35f, 0.35f, 0.0f},   {0.75f, -0.25f, 0.0f},
    };
    DvzColor color[5];
    float width[5];
    for (uint32_t i = 0; i < 5; i++)
    {
        color[i] = dvz_color_rgba(255, 255, 255, 255);
        width[i] = 4.0f;
    }
    uint32_t lengths[2] = {3, 2};
    AT(dvz_visual_set_data(visual, "position", position, 5) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "color", color, 5) == DVZ_OK);
    AT(dvz_visual_set_data(visual, "stroke_width_px", width, 5) == DVZ_OK);
    AT(dvz_vector_set_subpaths(visual, 2, lengths) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
    const DvzPathGpuCache* gpu = &_visual_family_state(visual)->vector.path_gpu;

    DvzDiagnosticReport report;
    DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    uint64_t size = 0;
    AT(_path_line_buffer_writes(stream, "_index", NULL, &size) == 1);
    AT(size == 18 * sizeof(uint32_t));
    _test_scene_stream_destroy(stream);
    AT(gpu->content_serial != 0 && !_path_stroke_upload_uncommitted(visual));

    // One open path of five points: four segments.
    AT(dvz_vector_set_subpaths(visual, 0, NULL) == DVZ_OK);
    AT(_path_line_emit_fails_on_payload(suite, figure, "path_distance", 0));
    AT(gpu->segment_count == 4 && _path_stroke_upload_uncommitted(visual));
    AT(_scene_figure_has_pending_render_work(figure));

    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_stroke_bundle_writes(stream) == 1);
    AT(_path_line_buffer_writes(stream, "_index", NULL, &size) == 1);
    AT(size == 24 * sizeof(uint32_t));
    _test_scene_stream_destroy(stream);
    AT(!_path_stroke_upload_uncommitted(visual));

    // Settled: the next emission does not upload the bundle again.
    stream = _path_line_emit(figure, &report);
    AT(stream != NULL);
    AT(_path_line_buffer_writes(stream, "_index", NULL, NULL) == 0);
    _test_scene_stream_destroy(stream);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ignore retained curved uploads while a vector draws its straight representation.
 *
 * @param suite active test context
 * @param item active case
 * @return zero on success
 */
int test_scene_vector_active_representation_pending(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    for (uint32_t scenario = 0; scenario < 2; scenario++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        DvzVisual* visual = dvz_vector(scene, 0);
        vec3 positions[5] = {{-.75f, -.25f, 0}, {-.35f, .25f, 0}, {0, -.1f, 0},
                             {.35f, .35f, 0}, {.75f, -.25f, 0}};
        vec3 vectors[5] = {{.1f, 0, 0}, {.1f, 0, 0}, {.1f, 0, 0}, {.1f, 0, 0}, {.1f, 0, 0}};
        DvzColor colors[5];
        float widths[5] = {4, 4, 4, 4, 4};
        for (uint32_t row = 0; row < 5; row++)
            colors[row] = dvz_color_rgba(255, 255, 255, 255);
        uint32_t lengths[2] = {3, 2};
        AT(dvz_visual_set_data(visual, "position", positions, 5) == DVZ_OK);
        AT(dvz_visual_set_data(visual, "color", colors, 5) == DVZ_OK);
        AT(dvz_visual_set_data(visual, "stroke_width_px", widths, 5) == DVZ_OK);
        AT(dvz_vector_set_subpaths(visual, 2, lengths) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
        DvzDiagnosticReport report;
        DvzDrp2CommandStream* stream = _path_line_emit(figure, &report);
        AT(stream != NULL);
        _test_scene_stream_destroy(stream);
        AT(!_scene_figure_has_pending_render_work(figure));
        if (scenario == 0)
        {
            // Fail a curved upload, then switch before retrying it.
            AT(dvz_vector_set_subpaths(visual, 0, NULL) == DVZ_OK);
            AT(_path_line_emit_fails_on_payload(suite, figure, "path_distance", 0));
            AT(_path_stroke_upload_uncommitted(visual));
        }
        AT(dvz_visual_set_data(visual, "vector", vectors, 5) == DVZ_OK);
        stream = _path_line_emit(figure, &report);
        AT(stream != NULL);
        _test_scene_stream_destroy(stream);
        AT(!_scene_figure_has_pending_render_work(figure));
        if (scenario == 1)
        {
            // Reset after realizing the straight route, retaining the inactive curved CPU data.
            AT(_scene_runtime_emitter_reset(scene));
            stream = _path_line_emit(figure, &report);
            AT(stream != NULL);
            _test_scene_stream_destroy(stream);
        }
        // Retaining an inactive bundle must not keep demand rendering permanently active.
        AT(_path_stroke_upload_uncommitted(visual));
        AT(!_scene_figure_has_pending_render_work(figure));
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Report physical columns from the same snapped attachment grid as rendering.
 *
 * @param suite active test context
 * @param item active case
 * @return zero on success
 */
int test_scene_path_line_status_fractional_columns(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const struct
    {
        float x, width;
        uint32_t target, columns;
        float scale;
    } cases[] = {
        {.005f, .102f, 100, 10, 1},
        {.0049f, .1002f, 100, 11, 1},
        {.105f, .102f, 100, 10, 1},
        {.005f, .102f, 125, 12, 1.25f},
        {.005f, .102f, 150, 15, 1.5f},
    };
    for (uint32_t owned = 0; owned < 2; owned++)
    for (uint32_t ci = 0; ci < DVZ_ARRAY_COUNT(cases); ci++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 100, 100, 0);
        DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){cases[ci].x, 0, cases[ci].width, 1});
        ANN(panel);
        if (owned)
        {
            DvzMsaaDesc msaa = dvz_msaa_desc();
            msaa.enabled = true;
            msaa.sample_count = 4;
            msaa.alpha_to_coverage = false;
            AT(dvz_panel_set_msaa(panel, &msaa) == DVZ_OK);
        }
        DvzVisual* path = _path_line_attach_rects(
            scene, panel, DVZ_VISUAL_VIEWPORT_PANEL, DVZ_VISUAL_CLIP_PANEL);
        ANN(path);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.shader_format_glsl = true;
        caps.max_color_sample_count = caps.max_depth_sample_count = 4;
        caps.render_target_format_rgba16float = true;
        caps.supports_color_blending = caps.supports_render_target_sampling = true;
        DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
        cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
        cfg.target_width = cfg.target_height = cases[ci].target;
        cfg.device_scale_x = cfg.device_scale_y = cases[ci].scale;
        DvzDiagnosticReport report = {0};
        dvz_diagnostic_report_init(&report);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        AT(stream != NULL);
        uint64_t columns = _path_line_columns(panel, path);
        if (columns != cases[ci].columns)
            log_warn("fractional columns owned=%u case=%u: got %" PRIu64 " expected %u",
                     owned, ci, columns, cases[ci].columns);
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
        AT(columns == cases[ci].columns);
    }
    return 0;
}
