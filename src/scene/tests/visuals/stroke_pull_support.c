/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Storage-pulled stroke-quad test support                                                      */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "stroke_pull_support.h"

#include <string.h>

#include "_alloc.h"
#include "_storage_window.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static const char* const TEST_STROKE_PULL_SUFFIXES[TEST_STROKE_PULL_PAYLOADS] = {
    "_position_start", "_position_end", "_color", "_line_width", "_index"};



/**
 * Return whether one label ends with one attribute suffix.
 *
 * @param label resource label, or NULL
 * @param suffix expected suffix, including the underscore upload-tag separator
 * @return whether the label ends with the suffix
 */
static bool _test_label_ends_with(const char* label, const char* suffix)
{
    ANN(suffix);
    if (label == NULL)
        return false;
    size_t label_len = strlen(label);
    size_t suffix_len = strlen(suffix);
    return label_len >= suffix_len && strcmp(label + label_len - suffix_len, suffix) == 0;
}



/**
 * Return the stroke payload slot of one buffer label, or UINT32_MAX.
 *
 * @param label resource label
 * @return payload slot
 */
static uint32_t _test_stroke_pull_slot(const char* label)
{
    for (uint32_t k = 0; k < TEST_STROKE_PULL_PAYLOADS; k++)
    {
        if (_test_label_ends_with(label, TEST_STROKE_PULL_SUFFIXES[k]))
            return k;
    }
    return UINT32_MAX;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether one render pipeline uses the storage-pulled stroke-quad ABI.
 *
 * The pipeline declares no vertex buffer slot, binding or attribute: the vertex stage reads every
 * row from set-1 storage bindings.
 *
 * @param cmd create-render-pipeline command
 * @return whether the layout matches
 */
bool _test_stroke_pull_layout(const DvzDrp2Command* cmd)
{
    ANN(cmd);
    return cmd->u.create_render_pipeline.binding_count == 0 &&
           cmd->u.create_render_pipeline.attr_count == 0 &&
           cmd->u.create_render_pipeline.vertex_buffer_slots == 0 &&
           cmd->u.create_render_pipeline.topology == DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}



/**
 * Collect the emitted pipeline, draw, bind and upload commands of one stroke-quad visual.
 *
 * The scene must hold one stroke-quad visual, so the last write of each payload label is its
 * upload and every indexed draw is one of its storage windows.
 *
 * @param stream emitted scene stream
 * @param pipeline_prefix label prefix of the stroke-quad pipelines, for example "_pipe_segmentg"
 * @param out output facts
 */
void _test_stroke_pull_scan(
    const DvzDrp2CommandStream* stream, const char* pipeline_prefix, TestStrokePullStream* out)
{
    ANN(stream);
    ANN(pipeline_prefix);
    ANN(out);
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    out->all_pipelines_pulled = true;
    uint64_t set1 = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        ANN(cmd);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE)
        {
            const char* label = dvz_drp2_stream_label(stream, cmd->u.create_render_pipeline.id);
            if (label != NULL && strstr(label, pipeline_prefix) == label)
            {
                out->pipeline_count++;
                out->all_pipelines_pulled =
                    out->all_pipelines_pulled && _test_stroke_pull_layout(cmd);
            }
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_SET_BIND_GROUP)
        {
            if (cmd->u.set_bind_group.slot == 1)
                set1 = cmd->u.set_bind_group.bind_group_id;
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER)
        {
            out->set_vertex_buffer_count++;
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
        {
            if (out->draw_count < TEST_STROKE_PULL_MAX_DRAWS)
            {
                out->draws[out->draw_count] = cmd;
                out->draw_set1[out->draw_count] = set1;
            }
            out->draw_count++;
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER)
        {
            uint32_t slot = _test_stroke_pull_slot(
                dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id));
            if (slot != UINT32_MAX)
            {
                out->writes[slot] = cmd;
                out->write_count++;
            }
        }
        else if (cmd->type == DVZ_DRP2_COMMAND_CREATE_BUFFER)
        {
            uint32_t slot =
                _test_stroke_pull_slot(dvz_drp2_stream_label(stream, cmd->u.create_buffer.id));
            if (slot != UINT32_MAX)
                out->creates[slot] = cmd;
        }
    }
}



/**
 * Apply the payload writes of one stream to the shadow of the GPU buffers.
 *
 * @param shadow the shadow
 * @param facts the stream facts
 * @return whether every write was applied
 */
bool _test_stroke_pull_shadow_apply(
    TestStrokePullShadow* shadow, const TestStrokePullStream* facts)
{
    ANN(shadow);
    ANN(facts);
    for (uint32_t k = 0; k < TEST_STROKE_PULL_PAYLOADS; k++)
    {
        const DvzDrp2Command* write = facts->writes[k];
        if (write == NULL)
            continue;
        if (write->u.write_buffer.data_raw == NULL)
            return false;
        uint64_t end = write->u.write_buffer.offset + write->u.write_buffer.size;
        if (end > shadow->capacity[k])
        {
            uint8_t* grown = (uint8_t*)dvz_realloc(shadow->bytes[k], (size_t)end);
            if (grown == NULL)
                return false;
            shadow->bytes[k] = grown;
            shadow->capacity[k] = end;
        }
        dvz_memcpy(
            shadow->bytes[k] + write->u.write_buffer.offset, (size_t)write->u.write_buffer.size,
            write->u.write_buffer.data_raw, (size_t)write->u.write_buffer.size);
        // Every stroke upload rewrites its whole logical extent from offset zero.
        shadow->size[k] = end;
    }
    return true;
}



/**
 * Free the shadow buffers.
 *
 * @param shadow the shadow
 */
void _test_stroke_pull_shadow_destroy(TestStrokePullShadow* shadow)
{
    ANN(shadow);
    for (uint32_t k = 0; k < TEST_STROKE_PULL_PAYLOADS; k++)
        dvz_free(shadow->bytes[k]);
    dvz_memset(shadow, sizeof(*shadow), 0, sizeof(*shadow));
}



/**
 * Check the pipelines and the per-window draws of one emitted stroke-quad visual.
 *
 * No vertex buffer is bound, and window w draws its 6 * n_w window-local indices from index zero
 * as one instance, with its own set-1 bind group.
 *
 * @param facts emitted stream facts
 * @param item_count expected logical item count
 * @param window_items expected items per storage window
 * @param expect_pipeline whether this frame must create the stroke-quad pipeline
 * @return 0 on success
 */
int _test_stroke_pull_check_draws(
    const TestStrokePullStream* facts, uint64_t item_count, uint64_t window_items,
    bool expect_pipeline)
{
    ANN(facts);
    AT(!expect_pipeline || facts->pipeline_count >= 1);
    AT(facts->all_pipelines_pulled);
    AT(facts->set_vertex_buffer_count == 0);
    uint32_t window_count = _scene_storage_window_count(item_count, window_items);
    AT(window_count > 0 && window_count <= TEST_STROKE_PULL_MAX_DRAWS);
    AT(facts->draw_count == window_count);
    for (uint32_t w = 0; w < window_count; w++)
    {
        uint64_t first = 0;
        uint64_t count = 0;
        AT(_scene_storage_window_range(item_count, window_items, w, &first, &count));
        const DvzDrp2Command* draw = facts->draws[w];
        ANN(draw);
        AT(draw->u.draw_indexed.index_count == count * DVZ_SCENE_STORAGE_QUAD_INDICES);
        AT(draw->u.draw_indexed.instance_count == 1);
        AT(draw->u.draw_indexed.first_index == 0);
        AT(draw->u.draw_indexed.base_vertex == 0);
        AT(draw->u.draw_indexed.first_instance == 0);
        AT(facts->draw_set1[w] != 0);
        // Each window has its own bind group.
        for (uint32_t v = 0; v < w; v++)
            AT(facts->draw_set1[v] != facts->draw_set1[w]);
    }
    return 0;
}



/**
 * Check the GPU contents of one stroke-quad visual against its authored rows.
 *
 * Each row array holds one row per item in source order, never a per-corner replica, and the
 * index payload is the window-local quad list of min(count, window_items) items.
 *
 * @param shadow GPU buffer shadow
 * @param start expected start rows
 * @param end expected end rows
 * @param colors expected colors
 * @param widths expected widths in physical pixels
 * @param count expected item count
 * @param window_items expected items per storage window
 * @return 0 on success
 */
int _test_stroke_pull_check_rows(
    const TestStrokePullShadow* shadow, const float* start, const float* end,
    const DvzColor* colors, const float* widths, uint64_t count, uint64_t window_items)
{
    ANN(shadow);
    const uint64_t strides[4] = {3 * sizeof(float), 3 * sizeof(float), sizeof(DvzColor), 4};
    for (uint32_t k = 0; k < 4; k++)
    {
        ANN(shadow->bytes[k]);
        AT(shadow->size[k] == count * strides[k]);
    }
    for (uint64_t i = 0; i < count; i++)
    {
        float up_start[3] = {0};
        float up_end[3] = {0};
        float up_width = 0;
        DvzColor up_color = {0};
        memcpy(up_start, shadow->bytes[TEST_STROKE_PULL_START] + i * strides[0], sizeof(up_start));
        memcpy(up_end, shadow->bytes[TEST_STROKE_PULL_END] + i * strides[1], sizeof(up_end));
        memcpy(&up_color, shadow->bytes[TEST_STROKE_PULL_COLOR] + i * strides[2], sizeof(up_color));
        memcpy(&up_width, shadow->bytes[TEST_STROKE_PULL_WIDTH] + i * strides[3], sizeof(up_width));
        for (uint32_t k = 0; k < 3; k++)
        {
            AC(up_start[k], start[3 * i + k], 1e-6f);
            AC(up_end[k], end[3 * i + k], 1e-6f);
        }
        AT(memcmp(&up_color, &colors[i], sizeof(DvzColor)) == 0);
        AC(up_width, widths[i], 1e-6f);
    }

    uint64_t index_count = _scene_storage_index_count(count, window_items);
    ANN(shadow->bytes[TEST_STROKE_PULL_INDEX]);
    AT(shadow->size[TEST_STROKE_PULL_INDEX] == index_count * sizeof(uint32_t));
    const uint32_t quad[DVZ_SCENE_STORAGE_QUAD_INDICES] = {0, 1, 2, 0, 2, 3};
    for (uint64_t j = 0; j < index_count / DVZ_SCENE_STORAGE_QUAD_INDICES; j++)
    {
        for (uint32_t k = 0; k < DVZ_SCENE_STORAGE_QUAD_INDICES; k++)
        {
            uint32_t index = 0;
            uint64_t offset = (DVZ_SCENE_STORAGE_QUAD_INDICES * j + k) * sizeof(index);
            memcpy(&index, shadow->bytes[TEST_STROKE_PULL_INDEX] + offset, sizeof(index));
            AT(index == 4u * (uint32_t)j + quad[k]);
        }
    }
    return 0;
}



/**
 * Return the create-bind-group command of one bind group id, or NULL.
 *
 * @param stream emitted scene stream
 * @param bind_group_id bind group id
 * @return the command
 */
const DvzDrp2Command*
_test_stroke_pull_bind_group(const DvzDrp2CommandStream* stream, uint64_t bind_group_id)
{
    ANN(stream);
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd != NULL && cmd->type == DVZ_DRP2_COMMAND_CREATE_BIND_GROUP &&
            cmd->u.create_bind_group.id == bind_group_id)
            return cmd;
    }
    return NULL;
}



/**
 * Emit one figure's stream with the requested shader format, checking for clean diagnostics.
 *
 * @param figure the figure
 * @param format target shader format
 * @return emitted stream owned by the caller, or NULL on failure
 */
DvzDrp2CommandStream* _test_stroke_pull_emit(DvzFigure* figure, DvzSceneShaderFormat format)
{
    ANN(figure);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    return _test_stroke_pull_emit_caps(figure, format, &caps);
}



/**
 * Emit one figure with explicit capabilities, logging every diagnostic.
 *
 * @param figure the figure
 * @param format the shader format
 * @param caps the capabilities; the shader-format flag is set from the format
 * @return the stream, or NULL when the emission failed or reported a diagnostic
 */
DvzDrp2CommandStream* _test_stroke_pull_emit_caps(
    DvzFigure* figure, DvzSceneShaderFormat format, const DvzCapabilitySnapshot* caps)
{
    ANN(figure);
    ANN(caps);
    DvzCapabilitySnapshot effective = *caps;
    effective.shader_format_wgsl = format == DVZ_SCENE_SHADER_FORMAT_WGSL;
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = format;
    DvzDrp2CommandStream* stream =
        _test_scene_emit_stream_ex(figure, &effective, &report, &emit_cfg);
    if (dvz_diagnostic_report_count(&report) != 0)
    {
        for (uint32_t i = 0; i < dvz_diagnostic_report_count(&report); i++)
        {
            const char* message = dvz_diagnostic_report_get(&report, i);
            log_error("stroke pull emission: %s", message != NULL ? message : "?");
        }
        _test_scene_stream_destroy(stream);
        return NULL;
    }
    return stream;
}



/**
 * Return the last buffer write of one stream whose resource label ends with a suffix.
 *
 * @param stream the stream
 * @param suffix label suffix, including the underscore upload-tag separator
 * @return the write command, or NULL
 */
const DvzDrp2Command*
_test_stroke_pull_find_write(const DvzDrp2CommandStream* stream, const char* suffix)
{
    ANN(stream);
    ANN(suffix);
    const DvzDrp2Command* found = NULL;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
            _test_label_ends_with(
                dvz_drp2_stream_label(stream, cmd->u.write_buffer.buffer_id), suffix))
            found = cmd;
    }
    return found;
}
