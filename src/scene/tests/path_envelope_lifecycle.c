/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Path envelope producer and resource lifecycle tests                                          */
/*************************************************************************************************/

/*
 * CPU-side checks of the envelope producer: the representation is resolved before the expanded
 * stroke bundle is allocated, widened domains are checked before any signed conversion, keyed
 * envelope buffers are reclaimed when their draw goes away, index build failures fail the
 * emission and retry, and each emission's own capabilities bound the plan.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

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
#include "frame_plan/emit.h"
#include "helpers.h"
#include "path/envelope.h"
#include "path/envelope_core.h"
#include "path/line_mode.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/stroke/internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define LIFE_ROWS 64u

/* The domain edges are stored as int32: |edge| <= 2^31 - 2 (span.c). */
#define LIFE_DOMAIN_LIMIT 2147483646ull

typedef struct
{
    uint32_t dispatches;     /* envelope dispatches */
    uint32_t envelope_draws; /* non-indexed draws of 6 vertices */
    uint32_t indexed_draws;
    uint32_t last_index_count; /* index count of the last indexed draw */
    uint32_t destroys;         /* DestroyBuffer commands */
    uint32_t bind_group_destroys; /* DestroyBindGroup commands */
} LifeFacts;



/**
 * Emit one figure with GLSL shaders at its logical size and the given capabilities.
 *
 * @param figure the figure
 * @param caps the capabilities, NULL for the default snapshot
 * @return the stream, or NULL on failure
 */
static DvzDrp2CommandStream* _life_emit_caps(DvzFigure* figure, const DvzCapabilitySnapshot* caps)
{
    DvzCapabilitySnapshot local = dvz_capability_snapshot();
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = figure->width;
    cfg.target_height = figure->height;
    DvzDrp2CommandStream* stream =
        _test_scene_emit_stream_ex(figure, caps != NULL ? caps : &local, &report, &cfg);
    if (stream == NULL)
        for (uint32_t di = 0; di < dvz_diagnostic_report_count(&report); di++)
            log_warn("path envelope emission: %s", dvz_diagnostic_report_get(&report, di));
    return stream;
}



/**
 * Emit one figure with the default capabilities.
 *
 * @param figure the figure
 * @return the stream, or NULL on failure
 */
static DvzDrp2CommandStream* _life_emit(DvzFigure* figure)
{
    return _life_emit_caps(figure, NULL);
}



/**
 * Emit one figure, expecting an error log, and keep its facts.
 *
 * @param suite the test suite
 * @param figure the figure
 * @param caps the capabilities, NULL for the default snapshot
 * @return the stream, or NULL on failure
 */
static DvzDrp2CommandStream* _life_emit_logged(
    TstContext* suite, DvzFigure* figure, const DvzCapabilitySnapshot* caps)
{
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream = _life_emit_caps(figure, caps);
    (void)tst_expect_error_end(suite);
    return stream;
}



/**
 * Emit one figure while the injected envelope index build fails once.
 *
 * @param suite the test suite, for the expected error
 * @param figure the figure
 * @return whether the emission failed on the injected build
 */
static bool _life_emit_index_fails(TstContext* suite, DvzFigure* figure)
{
    DvzScene* scene = figure->scene;
    const char* name = "envelope_index";
    size_t size = sizeof(scene->test.fail_payload_name);
    dvz_memcpy(scene->test.fail_payload_name, size, name, strlen(name) + 1);
    scene->test.fail_payload_skip = 0;
    tst_expect_error_begin(suite);
    DvzDrp2CommandStream* stream = _life_emit(figure);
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
 * Count the buffer writes whose resource label contains a fragment.
 *
 * @param stream the stream
 * @param fragment label fragment
 * @param out_size output size of the last match, or NULL
 * @return the number of matching writes
 */
static uint32_t
_life_writes(const DvzDrp2CommandStream* stream, const char* fragment, uint64_t* out_size)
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
        if (out_size != NULL)
            *out_size = cmd->u.write_buffer.size;
    }
    return writes;
}



/**
 * Count the writes of one exact per-visual resource key, such as `v0_position_start`.
 *
 * @param stream the stream
 * @param visual the visual
 * @param attr the attribute or payload name
 * @return the number of writes
 */
static uint32_t _life_visual_writes(
    const DvzDrp2CommandStream* stream, const DvzVisual* visual, const char* attr)
{
    char key[DVZ_SCENE_LABEL_SIZE];
    uint32_t index = (uint32_t)(visual - visual->scene->visuals);
    if (dvz_snprintf(key, sizeof(key), "v%u_%s", index, attr) <= 0)
        return UINT32_MAX;
    uint32_t writes = 0;
    uint32_t count = dvz_drp2_stream_count(stream);
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_WRITE_BUFFER)
            continue;
        const char* label = dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id);
        if (label != NULL && strcmp(label, key) == 0)
            writes++;
    }
    return writes;
}



/**
 * Return whether the committed emitter holds one per-visual resource key.
 *
 * @param visual the visual
 * @param attr the attribute or payload name
 * @return whether the key is resident
 */
static bool _life_resident(const DvzVisual* visual, const char* attr)
{
    char key[DVZ_SCENE_LABEL_SIZE];
    uint32_t index = (uint32_t)(visual - visual->scene->visuals);
    if (dvz_snprintf(key, sizeof(key), "v%u_%s", index, attr) <= 0)
        return false;
    return _resource_find(&visual->scene->emitter->resources, key) != NULL;
}



/**
 * Count the committed emitter resources whose key contains a fragment.
 *
 * @param scene the scene
 * @param fragment the key fragment, such as `_envelope_`
 * @return the count
 */
static uint32_t _life_keys(const DvzScene* scene, const char* fragment)
{
    const ConverterState* resources = &scene->emitter->resources;
    uint32_t n = 0;
    for (uint32_t i = 0; i < resources->count; i++)
        if (strstr(resources->resources[i].key, fragment) != NULL)
            n++;
    return n;
}



/**
 * Count cached envelope compute bind groups, including their concrete buffer generations.
 *
 * @param scene the scene
 * @return the number of retained envelope compute bind groups
 */
static uint32_t _life_compute_groups(const DvzScene* scene)
{
    const ConverterState* objects = &scene->emitter->objects;
    uint32_t count = 0;
    for (uint32_t i = 0; i < objects->count; i++)
    {
        const ResourceId* object = &objects->resources[i];
        if (strstr(object->key, "compute.path_envelope_") != NULL &&
            strstr(object->key, ".bg.") != NULL)
            count++;
    }
    return count;
}



/**
 * Collect the envelope dispatches, draws and buffer destructions of one stream.
 *
 * @param stream the stream
 * @param out output facts
 */
static void _life_facts(const DvzDrp2CommandStream* stream, LifeFacts* out)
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
            out->envelope_draws++;
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
        {
            out->indexed_draws++;
            out->last_index_count = cmd->u.draw_indexed.index_count;
        }
        if (cmd->type == DVZ_DRP2_COMMAND_DESTROY_BUFFER)
            out->destroys++;
        if (cmd->type == DVZ_DRP2_COMMAND_DESTROY_BIND_GROUP)
            out->bind_group_destroys++;
    }
}



/**
 * Fill a path with one x-monotone run, a uniform opaque colour and a uniform width.
 *
 * @param visual the path visual
 * @param n row count, at most LIFE_ROWS
 * @param rgba the colour
 * @param width the uniform width
 * @return whether the data was set
 */
static bool _life_fill(DvzVisual* visual, uint32_t n, DvzColor rgba, float width)
{
    vec3 position[LIFE_ROWS];
    DvzColor color[LIFE_ROWS];
    float widths[LIFE_ROWS];
    if (n < 2 || n > LIFE_ROWS)
        return false;
    for (uint32_t i = 0; i < n; i++)
    {
        position[i][0] = -0.9f + 1.8f * (float)i / (float)(n - 1);
        position[i][1] = 0.5f * sinf(0.3f * (float)i);
        position[i][2] = 0.0f;
        color[i] = rgba;
        widths[i] = width;
    }
    return dvz_visual_set_data(visual, "position", position, n) == DVZ_OK &&
           dvz_visual_set_data(visual, "color", color, n) == DVZ_OK &&
           dvz_visual_set_data(visual, "line_width", widths, n) == DVZ_OK;
}



/**
 * Set a uniform width on every row of a path.
 *
 * @param visual the path visual
 * @param n row count, at most LIFE_ROWS
 * @param width the width
 * @return whether the data was set
 */
static bool _life_width(DvzVisual* visual, uint32_t n, float width)
{
    float widths[LIFE_ROWS];
    if (n > LIFE_ROWS)
        return false;
    for (uint32_t i = 0; i < n; i++)
        widths[i] = width;
    return dvz_visual_set_data(visual, "line_width", widths, n) == DVZ_OK;
}



/**
 * Return the committed status of a path's single attachment in one panel.
 *
 * @param panel the panel
 * @param visual the path visual
 * @return the status, NOT_EMITTED when there is none
 */
static DvzPathLineStatus _life_status(const DvzPanel* panel, const DvzVisual* visual)
{
    DvzPathLineStatus status = {0};
    (void)dvz_panel_path_line_status(panel, visual, &status);
    return status;
}



/**
 * Detach a visual from one panel as the internal detach routes do.
 *
 * There is no public detach yet; this mirrors the private panel splice.
 *
 * @param panel the panel
 * @param visual the visual
 * @return whether an attachment was removed
 */
static bool _life_detach(DvzPanel* panel, const DvzVisual* visual)
{
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        if (panel->visuals[i].visual != visual)
            continue;
        for (uint32_t j = i + 1; j < panel->visual_count; j++)
            panel->visuals[j - 1] = panel->visuals[j];
        panel->visual_count--;
        dvz_memset(
            &panel->visuals[panel->visual_count], sizeof(DvzPanelAttach), 0,
            sizeof(DvzPanelAttach));
        for (uint32_t j = 0; j < panel->visual_count; j++)
            panel->visuals[j].insertion_index = j;
        return true;
    }
    return false;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Check that an eligible ENVELOPE path builds and uploads no expanded stroke bundle, while its
 * material still uploads; that a series fallback builds it; and that a return to the envelope
 * retires it and releases its CPU expansion.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_stroke_deferred(TstContext* suite, const TstCase* item)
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
    AT(_life_fill(path, 32, white, 4.0f));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    const DvzPathGpuCache* cache = &_visual_family_state(path)->path.gpu;

    // ENVELOPE from the first frame: the envelope and the material, no stroke payload at all.
    DvzDrp2CommandStream* stream = _life_emit(figure);
    AT(stream != NULL);
    LifeFacts facts = {0};
    _life_facts(stream, &facts);
    AT(facts.envelope_draws == 1 && facts.dispatches >= 5);
    AT(_life_writes(stream, "_envelope_position", NULL) == 1);
    AT(_life_visual_writes(stream, path, "material_params") == 1);
    const char* stroke[] = {"position_start", "position", "position_end", "position_next",
                            "line_width", "path_flags", "path_distance", "index"};
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(stroke); i++)
        AT(_life_visual_writes(stream, path, stroke[i]) == 0);
    _test_scene_stream_destroy(stream);
    AT(cache->position_prev == NULL && cache->indices == NULL && cache->vertex_count == 0);
    AT(_life_status(panel, path).effective == DVZ_PATH_LINE_ENVELOPE);
    AT(!_life_resident(path, "position_start"));
    AT(_life_resident(path, "material_params"));
    // Nothing is pending: the unbuilt stroke cache does not keep requesting frames.
    AT(!_scene_figure_has_pending_render_work(figure));

    // A series fallback builds the exact STROKED bundle in the same emission.
    DvzColor faint = dvz_color_rgba(255, 255, 255, 100);
    AT(dvz_visual_set_data_range(path, "color", 5, &faint, 1) == DVZ_OK);
    stream = _life_emit_logged(suite, figure, NULL);
    AT(stream != NULL);
    _life_facts(stream, &facts);
    AT(facts.envelope_draws == 0 && facts.dispatches == 0 && facts.indexed_draws >= 1);
    AT(_life_visual_writes(stream, path, "position_start") == 1);
    AT(_life_visual_writes(stream, path, "index") == 1);
    _test_scene_stream_destroy(stream);
    AT(cache->vertex_count == 4u * 31u && cache->index_count == 6u * 31u);
    AT(facts.last_index_count == cache->index_count);
    DvzPathLineStatus status = _life_status(panel, path);
    AT(status.effective == DVZ_PATH_LINE_STROKED);
    AT(status.reason == DVZ_PATH_LINE_REASON_NOT_OPAQUE);
    AT(_life_resident(path, "position_start"));
    // No envelope buffer survives the fallback.
    AT(_life_keys(scene, "_envelope_") == 0);

    // Eligible again: the envelope returns, the bundle is retired, its expansion released.
    AT(dvz_visual_set_data_range(path, "color", 5, &white, 1) == DVZ_OK);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _life_facts(stream, &facts);
    AT(facts.envelope_draws == 1);
    AT(facts.destroys >= 9);
    AT(_life_visual_writes(stream, path, "position_start") == 0);
    _test_scene_stream_destroy(stream);
    for (uint32_t i = 0; i < DVZ_ARRAY_COUNT(stroke); i++)
        AT(!_life_resident(path, stroke[i]));
    AT(_life_resident(path, "material_params"));
    AT(cache->position_prev == NULL && cache->vertex_count == 0);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Back to STROKED: the bundle is rebuilt from the retained attributes.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_STROKED) == DVZ_OK);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _life_facts(stream, &facts);
    AT(facts.envelope_draws == 0 && facts.indexed_draws >= 1);
    AT(facts.last_index_count == 6u * 31u);
    AT(_life_visual_writes(stream, path, "position_start") == 1);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check the six-million-row case: the packed envelope data fits the default buffer limit while
 * the stroked expansion does not, and an ENVELOPE path draws without building it.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_dense_rows(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const uint64_t n = 6000000;
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    // Packed positions fit; one expanded stroke payload (4 vertices per segment) does not.
    AT(12u * n <= caps.max_buffer_size);
    AT(12u * 4u * (n - 1) > caps.max_buffer_size);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    vec3* position = (vec3*)dvz_calloc((size_t)n, sizeof(vec3));
    DvzColor* color = (DvzColor*)dvz_calloc((size_t)n, sizeof(DvzColor));
    float* width = (float*)dvz_calloc((size_t)n, sizeof(float));
    AT(position != NULL && color != NULL && width != NULL);
    for (uint64_t i = 0; i < n; i++)
    {
        position[i][0] = -0.95f + 1.9f * (float)((double)i / (double)(n - 1));
        position[i][1] = 0.5f * sinf(0.001f * (float)i);
        position[i][2] = 0.0f;
        color[i] = dvz_color_rgba(255, 255, 255, 255);
        width[i] = 2.0f;
    }
    AT(dvz_visual_set_data(path, "position", position, (uint32_t)n) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", color, (uint32_t)n) == DVZ_OK);
    AT(dvz_visual_set_data(path, "line_width", width, (uint32_t)n) == DVZ_OK);
    dvz_free(position);
    dvz_free(color);
    dvz_free(width);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);

    DvzDrp2CommandStream* stream = _life_emit_caps(figure, &caps);
    AT(stream != NULL);
    LifeFacts facts = {0};
    _life_facts(stream, &facts);
    uint64_t size = 0;
    AT(_life_writes(stream, "_envelope_position", &size) == 1);
    AT(size == 12u * n);
    AT(_life_visual_writes(stream, path, "position_start") == 0);
    AT(_life_visual_writes(stream, path, "path_distance") == 0);
    AT(facts.envelope_draws == 1 && facts.dispatches >= 5);
    _test_scene_stream_destroy(stream);
    const DvzPathGpuCache* cache = &_visual_family_state(path)->path.gpu;
    AT(cache->position_prev == NULL && cache->vertex_count == 0);
    DvzPathLineStatus status = _life_status(panel, path);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(status.reason == DVZ_PATH_LINE_REASON_NONE);
    AT(status.span_samples == n);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that widened domains and reaches are bounded before any signed conversion: a finite
 * width of 1e20 is a structured RESOURCE_LIMIT with no envelope allocation, a large but
 * representable width is refused by the slot limit instead, and the exact STROKED fallback is
 * built after planning with the draw counts of the built bundle.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_domain_limits(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    // The planner bound itself, at and around the int32 edges.
    int64_t left = 0, right = 0;
    DvzPathEnvelopeVerdict v = _path_envelope_domain(0.0, 128.0, 1e20, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(v.detail[0] == UINT64_MAX && v.detail[1] == LIFE_DOMAIN_LIMIT);
    AT(left == 0 && right == 0);
    v = _path_envelope_domain(0.0, 128.0, INFINITY, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT && v.detail[0] == UINT64_MAX);
    v = _path_envelope_domain(0.0, 128.0, NAN, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    v = _path_envelope_domain(0.0, 128.0, -1.0, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    v = _path_envelope_domain(NAN, 128.0, 1.0, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_UNSUPPORTED_VIEW);
    v = _path_envelope_domain(0.0, 128.0, 3.0, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_NONE && left == -4 && right == 132);
    // Largest accepted reach: left = -(2^31 - 2) exactly.
    double edge = (double)LIFE_DOMAIN_LIMIT - 1.0;
    v = _path_envelope_domain(0.0, 1.0, edge - 2.0, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_NONE);
    AT(left == -(int64_t)LIFE_DOMAIN_LIMIT + 2 && right == (int64_t)LIFE_DOMAIN_LIMIT - 1);
    v = _path_envelope_domain(0.0, 1.0, edge, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    v = _path_envelope_domain(-1.0, 0.0, edge, &left, &right);
    AT(v.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    const uint32_t n = 32;
    AT(_life_fill(path, n, dvz_color_rgba(255, 255, 255, 255), 4.0f));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    DvzDrp2CommandStream* stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_status(panel, path).effective == DVZ_PATH_LINE_ENVELOPE);

    // A finite width of 1e20: RESOURCE_LIMIT on the reach, no envelope upload or pass, and the
    // bundle built after planning with the counts its draw uses.
    AT(_life_width(path, n, 1e20f));
    stream = _life_emit_logged(suite, figure, NULL);
    AT(stream != NULL);
    LifeFacts facts = {0};
    _life_facts(stream, &facts);
    AT(facts.dispatches == 0 && facts.envelope_draws == 0 && facts.indexed_draws >= 1);
    AT(_life_writes(stream, "_envelope_", NULL) == 0);
    AT(_life_visual_writes(stream, path, "position_start") == 1);
    _test_scene_stream_destroy(stream);
    const DvzPathGpuCache* cache = &_visual_family_state(path)->path.gpu;
    AT(cache->index_count == 6u * (n - 1) && facts.last_index_count == cache->index_count);
    DvzPathLineStatus status = _life_status(panel, path);
    AT(status.effective == DVZ_PATH_LINE_STROKED);
    AT(status.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(status.reason_detail[0] == UINT64_MAX && status.reason_detail[1] == LIFE_DOMAIN_LIMIT);
    AT(_life_keys(scene, "_envelope_") == 0);

    // A representable reach: the domain fits, the slot table does not (more than 2^20 columns).
    AT(_life_width(path, n, 1e7f));
    stream = _life_emit_logged(suite, figure, NULL);
    AT(stream != NULL);
    _life_facts(stream, &facts);
    AT(facts.dispatches == 0 && facts.envelope_draws == 0);
    _test_scene_stream_destroy(stream);
    status = _life_status(panel, path);
    AT(status.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(status.reason_detail[1] == (128ull << 20) / (4u * DVZ_PATH_ENVELOPE_INSTANCE_BYTES));

    // Back to a small width: the envelope resumes.
    AT(_life_width(path, n, 4.0f));
    stream = _life_emit(figure);
    AT(stream != NULL);
    _life_facts(stream, &facts);
    AT(facts.envelope_draws == 1 && facts.dispatches >= 5);
    _test_scene_stream_destroy(stream);
    AT(_life_status(panel, path).effective == DVZ_PATH_LINE_ENVELOPE);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that keyed envelope buffers are reclaimed when their draw goes away: hiding, detaching,
 * panel destruction, mode changes and visual destruction, and that repeated panel creation
 * stays bounded.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_reclaim(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 96, 0);
    ANN(figure);
    DvzPanel* a = dvz_panel_full(figure);
    ANN(a);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_life_fill(path, 32, dvz_color_rgba(255, 255, 255, 255), 4.0f));
    AT(dvz_panel_add_visual(a, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    const DvzPathLineState* line = &_visual_family_state(path)->path.line;

    // Three shared buffers and three per attachment.
    DvzDrp2CommandStream* stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 6);
    uint32_t one_attach_groups = _life_compute_groups(scene);
    AT(one_attach_groups > 0);

    // Hidden: no draw, no envelope buffer.
    AT(dvz_visual_set_visible(path, false) == DVZ_OK);
    stream = _life_emit(figure);
    AT(stream != NULL);
    LifeFacts facts = {0};
    _life_facts(stream, &facts);
    AT(facts.destroys >= 6 && facts.bind_group_destroys == one_attach_groups);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 0);
    AT(_life_compute_groups(scene) == 0);
    AT(dvz_visual_set_visible(path, true) == DVZ_OK);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 6);

    // A second attachment, then its detach: only its own buffers go.
    DvzPanelDesc desc = dvz_panel_desc();
    DvzPanel* b = dvz_panel(figure, &desc);
    ANN(b);
    AT(dvz_panel_add_visual(b, path, NULL) == DVZ_OK);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 9);
    AT(_life_detach(b, path));
    stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 6);
    AT(_life_status(a, path).effective == DVZ_PATH_LINE_ENVELOPE);

    // Panel destruction ends the last attachment: every buffer goes.
    dvz_panel_destroy(a);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 0);
    AT(_life_compute_groups(scene) == 0);

    // Repeated panel creation and destruction stays bounded.
    for (uint32_t i = 0; i < 24; i++)
    {
        DvzPanel* p = dvz_panel(figure, &desc);
        ANN(p);
        AT(dvz_panel_add_visual(p, path, NULL) == DVZ_OK);
        stream = _life_emit(figure);
        AT(stream != NULL);
        _test_scene_stream_destroy(stream);
        AT(_life_keys(scene, "_envelope_") == 6);
        AT(_life_compute_groups(scene) <= one_attach_groups);
        dvz_panel_destroy(p);
        stream = _life_emit(figure);
        AT(stream != NULL);
        _test_scene_stream_destroy(stream);
        AT(_life_keys(scene, "_envelope_") == 0);
        AT(_life_compute_groups(scene) == 0);
    }
    AT(line->status_count <= 2);
    AT(!_scene_figure_has_pending_render_work(figure));

    // A mode change retires them too.
    DvzPanel* c = dvz_panel(figure, &desc);
    ANN(c);
    AT(dvz_panel_add_visual(c, path, NULL) == DVZ_OK);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 6);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 0);
    AT(_life_compute_groups(scene) == 0);

    // And the visual's destruction.
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 6);
    dvz_visual_destroy(path);
    stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_keys(scene, "_envelope_") == 0);
    AT(_life_compute_groups(scene) == 0);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that a failed index build fails the emission and keeps its demand, and that the same
 * source then recovers with no edit, after a committed envelope frame and after a full position
 * replacement; and that valid nonfinite data is a fallback, not a failure.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_index_retry(TstContext* suite, const TstCase* item)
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
    uint32_t n = 32;
    AT(_life_fill(path, n, dvz_color_rgba(255, 255, 255, 255), 4.0f));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    DvzDrp2CommandStream* stream = _life_emit(figure);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    DvzPathLineStatus status = _life_status(panel, path);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    uint64_t serial = status.emit_serial;
    DvzPathEnvelopeState* state = _visual_family_state(path)->path.line.envelope;
    AT(state != NULL && !state->retry);

    // After a committed envelope frame: an edit that rebuilds the index, whose build fails.
    AT(dvz_path_set_subpaths(path, 1, &n) == DVZ_OK);
    AT(_life_emit_index_fails(suite, figure));
    AT(state->retry);
    AT(_scene_figure_has_pending_render_work(figure));
    status = _life_status(panel, path);
    AT(status.emit_serial == serial && status.effective == DVZ_PATH_LINE_ENVELOPE);
    // Same source, no edit: the retry recovers.
    stream = _life_emit(figure);
    AT(stream != NULL);
    LifeFacts facts = {0};
    _life_facts(stream, &facts);
    AT(facts.envelope_draws == 1);
    _test_scene_stream_destroy(stream);
    AT(!state->retry);
    status = _life_status(panel, path);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE && status.emit_serial > serial);
    AT(!_scene_figure_has_pending_render_work(figure));

    // After a full position replacement.
    AT(_life_fill(path, n, dvz_color_rgba(0, 128, 255, 255), 4.0f));
    AT(_life_emit_index_fails(suite, figure));
    AT(state->retry);
    AT(_scene_figure_has_pending_render_work(figure));
    stream = _life_emit(figure);
    AT(stream != NULL);
    uint64_t size = 0;
    AT(_life_writes(stream, "_envelope_position", &size) == 1 && size == 12u * n);
    _life_facts(stream, &facts);
    AT(facts.envelope_draws == 1 && facts.dispatches >= 5);
    _test_scene_stream_destroy(stream);
    AT(!state->retry);
    AT(_life_status(panel, path).effective == DVZ_PATH_LINE_ENVELOPE);
    AT(!_scene_figure_has_pending_render_work(figure));

    // Valid nonfinite data is not a failure: the attachment falls back with its reason.
    vec3 gaps[LIFE_ROWS];
    for (uint32_t i = 0; i < n; i++)
    {
        gaps[i][0] = NAN;
        gaps[i][1] = 0.0f;
        gaps[i][2] = 0.0f;
    }
    AT(dvz_visual_set_data(path, "position", gaps, n) == DVZ_OK);
    stream = _life_emit_logged(suite, figure, NULL);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!state->retry);
    status = _life_status(panel, path);
    AT(status.effective == DVZ_PATH_LINE_STROKED);
    AT(status.reason == DVZ_PATH_LINE_REASON_NO_FINITE_RUNS);
    AT(!_scene_figure_has_pending_render_work(figure));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that each emission's own capabilities bound the plan: smaller supplied capabilities give
 * a per-attachment RESOURCE_LIMIT before any envelope allocation, whatever the scene default,
 * and larger ones recover without a source edit.
 *
 * @param suite the test suite
 * @param item the test case
 * @return 0 on success
 */
int test_scene_path_envelope_emit_caps(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 512, 96, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    AT(_life_fill(path, 16, dvz_color_rgba(255, 255, 255, 255), 4.0f));
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);

    // 512 columns need more than 256 slots; a 32 KiB buffer holds 256 slots of instances. The
    // scene default stays large: only the supplied snapshot may bound this emission.
    DvzCapabilitySnapshot limited_caps = dvz_capability_snapshot();
    limited_caps.max_buffer_size = 32768;
    AT(scene->caps.max_buffer_size == 0 || scene->caps.max_buffer_size > limited_caps.max_buffer_size);
    DvzDrp2CommandStream* stream = _life_emit_logged(suite, figure, &limited_caps);
    AT(stream != NULL);
    LifeFacts facts = {0};
    _life_facts(stream, &facts);
    AT(facts.dispatches == 0 && facts.envelope_draws == 0 && facts.indexed_draws >= 1);
    AT(_life_writes(stream, "_envelope_", NULL) == 0);
    _test_scene_stream_destroy(stream);
    DvzPathLineStatus status = _life_status(panel, path);
    AT(status.effective == DVZ_PATH_LINE_STROKED);
    AT(status.reason == DVZ_PATH_LINE_REASON_RESOURCE_LIMIT);
    AT(status.reason_detail[0] > 256);
    AT(status.reason_detail[1] == 32768u / (4u * DVZ_PATH_ENVELOPE_INSTANCE_BYTES));
    AT(_life_keys(scene, "_envelope_") == 0);
    // The attempt context is restored after the emission.
    AT(!figure->emit_target_active && figure->emit_max_buffer_size == 0);

    // Larger capabilities, same source: the envelope is drawn.
    stream = _life_emit(figure);
    AT(stream != NULL);
    _life_facts(stream, &facts);
    AT(facts.envelope_draws == 1 && facts.dispatches >= 5);
    _test_scene_stream_destroy(stream);
    status = _life_status(panel, path);
    AT(status.effective == DVZ_PATH_LINE_ENVELOPE);
    AT(status.reason == DVZ_PATH_LINE_REASON_NONE);

    // A small scene default does not bound an emission supplied with larger capabilities.
    uint64_t scene_default = scene->caps.max_buffer_size;
    scene->caps.max_buffer_size = 32768;
    DvzCapabilitySnapshot large = dvz_capability_snapshot();
    stream = _life_emit_caps(figure, &large);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_status(panel, path).effective == DVZ_PATH_LINE_ENVELOPE);
    scene->caps.max_buffer_size = scene_default;

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * One figure cannot settle another figure's source/reset demand or retire its stroke bundle.
 *
 * @param suite the suite
 * @param item the case
 * @return zero on success
 */
int test_scene_path_envelope_multiple_figures(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* a = dvz_figure(scene, 128, 96, 0);
    DvzFigure* b = dvz_figure(scene, 128, 96, 0);
    DvzPanel* pa = dvz_panel_full(a);
    DvzPanel* pb = dvz_panel_full(b);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(a);
    ANN(b);
    ANN(pa);
    ANN(pb);
    ANN(path);
    AT(_life_fill(path, 32, dvz_color_rgba(255, 255, 255, 255), 4.0f));
    AT(dvz_panel_add_visual(pa, path, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(pb, path, NULL) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_ENVELOPE) == DVZ_OK);
    DvzDrp2CommandStream* stream = _life_emit(a);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_scene_figure_has_pending_render_work(b));
    stream = _life_emit(b);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(a));
    AT(!_scene_figure_has_pending_render_work(b));

    AT(_life_fill(path, 32, dvz_color_rgba(0, 128, 255, 255), 4.0f));
    AT(_scene_figure_has_pending_render_work(a));
    AT(_scene_figure_has_pending_render_work(b));
    stream = _life_emit(a);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(a));
    AT(_scene_figure_has_pending_render_work(b));
    uint64_t previous_b = _life_status(pb, path).emit_serial;
    const char* fault = "envelope_params";
    dvz_memcpy(
        scene->test.fail_payload_name, sizeof(scene->test.fail_payload_name), fault,
        strlen(fault) + 1);
    scene->test.fail_payload_skip = 0;
    stream = _life_emit_logged(suite, b, NULL);
    AT(stream == NULL && scene->test.fail_payload_name[0] == '\0');
    AT(_life_status(pb, path).emit_serial == previous_b);
    AT(_scene_figure_has_pending_render_work(b));
    stream = _life_emit(b);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(a));
    AT(!_scene_figure_has_pending_render_work(b));

    AT(_scene_runtime_emitter_reset(scene));
    AT(_scene_figure_has_pending_render_work(a));
    AT(_scene_figure_has_pending_render_work(b));
    stream = _life_emit(a);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(a));
    AT(_scene_figure_has_pending_render_work(b));
    stream = _life_emit(b);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(a));
    AT(!_scene_figure_has_pending_render_work(b));

    // B requests a controller mode outside the envelope contract, so only B needs STROKED.
    // A must retain the shared expansion even though A itself draws the envelope.
    AT(_life_detach(pb, path));
    DvzVisualAttachDesc fallback = dvz_visual_attach_desc();
    fallback.controller_mode = DVZ_CONTROLLER_APPLY_VIEW_PROJ;
    AT(dvz_panel_add_visual(pb, path, &fallback) == DVZ_OK);
    stream = _life_emit_logged(suite, b, NULL);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_status(pb, path).effective == DVZ_PATH_LINE_STROKED);
    AT(_life_resident(path, "position_start"));
    const float* expansion = _visual_family_state(path)->path.gpu.position_prev;
    AT(expansion != NULL);
    stream = _life_emit(a);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_status(pa, path).effective == DVZ_PATH_LINE_ENVELOPE);
    AT(_life_resident(path, "position_start"));
    AT(_visual_family_state(path)->path.gpu.position_prev == expansion);
    AT(_life_fill(path, 32, dvz_color_rgba(128, 255, 0, 255), 4.0f));
    stream = _life_emit(a);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_scene_figure_has_pending_render_work(b));
    AT(_life_resident(path, "position_start"));
    stream = _life_emit(b);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(!_scene_figure_has_pending_render_work(a));
    AT(!_scene_figure_has_pending_render_work(b));
    // Once B also draws ENVELOPE, no live attachment owns the shared expansion.
    AT(_life_detach(pb, path));
    AT(dvz_panel_add_visual(pb, path, NULL) == DVZ_OK);
    stream = _life_emit(b);
    AT(stream != NULL);
    _test_scene_stream_destroy(stream);
    AT(_life_status(pb, path).effective == DVZ_PATH_LINE_ENVELOPE);
    AT(!_life_resident(path, "position_start"));
    AT(_visual_family_state(path)->path.gpu.position_prev == NULL);
    dvz_scene_destroy(scene);
    return 0;
}
