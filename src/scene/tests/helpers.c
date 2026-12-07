/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene test helpers                                                                           */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../canvas/canvas_internal.h"
#include "../../drp2/_stream.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2.h"
#include "datoviz/vk/gpu_ctx.h"
#include "datoviz/vk/instance.h"
#include "frame_plan/emit.h"
#include "helpers.h"
#include "testing.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/*************************************************************************************************/

#define TEST_SCENE_MAX_ARTIFACT_STREAMS 4096u

static const DvzDrp2CommandStream* _artifact_streams[TEST_SCENE_MAX_ARTIFACT_STREAMS] = {0};
static DvzSceneFrameArtifact* _artifacts[TEST_SCENE_MAX_ARTIFACT_STREAMS] = {0};



static bool _test_scene_register_artifact(DvzSceneFrameArtifact* artifact)
{
    ANN(artifact);
    const DvzDrp2CommandStream* stream = dvz_scene_frame_artifact_stream(artifact);
    if (stream == NULL)
        return false;
    for (uint32_t i = 0; i < TEST_SCENE_MAX_ARTIFACT_STREAMS; i++)
    {
        if (_artifacts[i] == NULL)
        {
            _artifacts[i] = artifact;
            _artifact_streams[i] = stream;
            return true;
        }
    }
    return false;
}



DvzDrp2CommandStream* _test_scene_emit_stream_ex(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report,
    const DvzFramePlanEmitConfig* cfg)
{
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, caps, report, cfg);
    if (artifact == NULL)
        return NULL;
    if (!_test_scene_register_artifact(artifact))
    {
        dvz_scene_frame_artifact_destroy(artifact);
        return NULL;
    }
    return (DvzDrp2CommandStream*)(uintptr_t)dvz_scene_frame_artifact_stream(artifact);
}



DvzDrp2CommandStream* _test_scene_emit_stream(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report)
{
    return _test_scene_emit_stream_ex(figure, caps, report, NULL);
}



void _test_scene_stream_destroy(DvzDrp2CommandStream* stream)
{
    if (stream == NULL)
        return;
    for (uint32_t i = 0; i < TEST_SCENE_MAX_ARTIFACT_STREAMS; i++)
    {
        if (_artifact_streams[i] == stream)
        {
            DvzSceneFrameArtifact* artifact = _artifacts[i];
            _artifact_streams[i] = NULL;
            _artifacts[i] = NULL;
            dvz_scene_frame_artifact_destroy(artifact);
            return;
        }
    }
    dvz_drp2_stream_destroy(stream);
}



bool _captured_log_contains(const TstContext* suite, const char* needle)
{
    ANN(suite);
    ANN(needle);
    for (uint32_t i = 0; i < tst_log_capture_count(suite); i++)
    {
        const TstLogRecord* rec = tst_log_capture_get(suite, i);
        if (rec != NULL && strstr(rec->message, needle) != NULL)
            return true;
    }
    return false;
}


/**
 * Return the RGBA pixel pointer at integer coordinates.
 *
 * @param rgba the captured RGBA buffer
 * @param width the image width in pixels
 * @param height the image height in pixels
 * @param x the x pixel coordinate
 * @param y the y pixel coordinate
 * @return the pointer to the first RGBA byte
 */
const uint8_t* _pixel_at(
    const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t x, uint32_t y)
{
    ANN(rgba);
    ASSERT(x < width);
    ASSERT(y < height);
    return &rgba[4 * ((uint64_t)y * width + x)];
}


/**
 * Probe whether the current runtime can create a Vulkan instance for scene runtime tests.
 *
 * @return true when the runtime can create a Vulkan instance, false otherwise
 */
bool _scene_vklite_runtime_available(void)
{
    DvzInstanceConfig cfg = dvz_instance_config();
    cfg.flags = 0;
    DvzInstance* instance = dvz_instance_create(&cfg);
    if (instance == NULL)
    {
        log_warn("scene vklite runtime unavailable because Vulkan instance creation failed");
        return false;
    }
    dvz_instance_destroy(instance);
    return true;
}


/**
 * Retire the helper's captured token before its canvas command buffer is reused or freed.
 *
 * @param command_buffer completed or never-submitted canvas command buffer
 * @param user_data borrowed helper state
 */
static void _scene_canvas_drp2_completed(VkCommandBuffer command_buffer, void* user_data)
{
    SceneCanvasDrawState* state = (SceneCanvasDrawState*)user_data;
    if (state->frame_token.generation == 0 || state->frame_commands != command_buffer)
        return;
    if (state->frame_submitted)
        (void)dvz_drp2_runtime_frame_completed(state->runtime, state->frame_token);
    else
    {
        (void)dvz_drp2_runtime_frame_discarded(state->runtime, state->frame_token);
        state->execute_ok = false;
    }
    state->frame_token = (DvzDrp2FrameToken){0};
    state->frame_commands = VK_NULL_HANDLE;
    state->frame_submitted = false;
}



/**
 * Submit the helper frame and declare its token using the actual submission timeline.
 *
 * @param canvas canvas owning the command buffer
 * @param state helper state retaining the recording token
 * @return canvas submission result, or negative on a failed token declaration
 */
int _scene_canvas_drp2_submit(DvzCanvas* canvas, SceneCanvasDrawState* state)
{
    const uint64_t previous_value = canvas->timeline_value;
    const int result = dvz_canvas_submit(canvas);
    if (state->frame_token.generation == 0)
        return result;
    if (canvas->timeline_value > previous_value)
    {
        state->frame_submitted = true;
        if (!dvz_drp2_runtime_frame_submitted(state->runtime, state->frame_token))
            return -1;
    }
    else
    {
        (void)dvz_drp2_runtime_frame_discarded(state->runtime, state->frame_token);
        state->frame_token = (DvzDrp2FrameToken){0};
        state->frame_commands = VK_NULL_HANDLE;
        state->execute_ok = false;
        // The helper fails this test; the discarded runtime must be reset before any retry.
        return -1;
    }
    return result;
}



/**
 * Draw one scene frame through DRP2 and copy its runtime target into the canvas frame.
 *
 * @param canvas the canvas
 * @param frame the borrowed stream frame
 * @param user_data callback state
 */
void _scene_canvas_drp2_draw(
    DvzCanvas* canvas, const DvzStreamFrame* frame, void* user_data)
{
    ANN(frame);
    SceneCanvasDrawState* state = (SceneCanvasDrawState*)user_data;
    ANN(state);

    DvzFramePlan* plan = dvz_frame_plan("figure.canvas.offscreen", state->callback_count);
    if (plan == NULL)
        return;

    _dvz_canvas_set_commands_completed_callback(canvas, _scene_canvas_drp2_completed, state);
    state->attach_ok =
        dvz_drp2_runtime_attach_frame_target_ex(state->runtime, 1, frame, &state->frame_token);
    if (state->attach_ok)
        state->frame_commands = frame->command_buffer;
    state->emit_cfg.color_target_format = (DvzFormat)frame->color_format;
    state->emit_cfg.target_width = frame->extent.width;
    state->emit_cfg.target_height = frame->extent.height;
    DvzFramePlanVisualMeta metadata = {0};
    metadata.buffer_index = UINT32_MAX;
    dvz_strlcpy(metadata.position_id, "buf.point.position", sizeof(metadata.position_id));
    state->emit_ok = dvz_frame_plan_upload(plan, "buf.point.position", 0, 16, "point.position") &&
                     dvz_frame_plan_render(
                         plan, "panel.0", "target.panel.0.color", false) &&
                     dvz_frame_plan_render_visual(plan, "visual.point.0") &&
                     dvz_frame_plan_render_visual_metadata(plan, &metadata);

    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzDrp2CommandStream* stream = NULL;
    if (state->attach_ok && state->emit_ok)
    {
        stream = dvz_frame_plan_emitter_emit_drp2(
            state->emitter, plan, &state->caps, &report, &state->emit_cfg);
        state->emit_ok = stream != NULL && dvz_diagnostic_report_count(&report) == 0;
        state->direct_target_ok = state->emit_ok;
        for (uint32_t i = 0; state->direct_target_ok && i < dvz_drp2_stream_count(stream); i++)
        {
            state->direct_target_ok =
                dvz_drp2_command_type(dvz_drp2_stream_get(stream, i)) !=
                DVZ_DRP2_COMMAND_CREATE_TEXTURE;
        }
    }
    if (state->emit_ok)
    {
        DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(state->runtime, stream);
        state->execute_ok = result.ok && result.code == DVZ_DRP2_VALIDATION_OK;
    }

    _test_scene_stream_destroy(stream);
    dvz_frame_plan_destroy(plan);
    state->callback_count++;
}


/**
 * Read a text fixture file into an owned NUL-terminated string.
 *
 * @param path the fixture path
 * @return the owned fixture contents, or NULL on failure
 */
char* _read_text_fixture(const char* path)
{
    ANN(path);

    FILE* file = fopen(path, "rb");
    if (file == NULL)
        return NULL;

    if (fseek(file, 0, SEEK_END) != 0)
    {
        fclose(file);
        return NULL;
    }
    long size = ftell(file);
    if (size < 0)
    {
        fclose(file);
        return NULL;
    }
    rewind(file);

    char* out = (char*)dvz_malloc((uint64_t)size + 1);
    if (out == NULL)
    {
        fclose(file);
        return NULL;
    }

    size_t nread = fread(out, 1, (size_t)size, file);
    fclose(file);
    if (nread != (size_t)size)
    {
        dvz_free(out);
        return NULL;
    }
    out[size] = '\0';
    return out;
}


/**
 * Assert that a DRP2 stream serializes exactly like a committed fixture.
 *
 * @param stream the command stream
 * @param name the fixture name to use during serialization
 * @param path the committed fixture path
 * @return 0 on success, 1 on mismatch or fixture write failure
 * @note Set DVZ_UPDATE_SCENE_FIXTURES=1 to refresh textual fixtures intentionally.
 */
int _assert_stream_matches_fixture(
    DvzDrp2CommandStream* stream, const char* name, const char* path)
{
    ANN(stream);
    ANN(name);
    ANN(path);

    char* json = dvz_drp2_stream_json(stream, name);
    ANN(json);

    const char* update = getenv("DVZ_UPDATE_SCENE_FIXTURES");
    if (update != NULL && strcmp(update, "1") == 0)
    {
        FILE* file = fopen(path, "wb");
        if (file == NULL)
        {
            dvz_drp2_stream_json_destroy(json);
            return 1;
        }
        size_t size = strlen(json);
        bool written = fwrite(json, 1, size, file) == size;
        written = fclose(file) == 0 && written;
        if (!written)
        {
            dvz_drp2_stream_json_destroy(json);
            return 1;
        }
    }

    char* fixture = _read_text_fixture(path);
    ANN(fixture);

    int out = strcmp(json, fixture) == 0 ? 0 : 1;
    dvz_free(fixture);
    dvz_drp2_stream_json_destroy(json);
    return out;
}


/**
 * Count WRITE_BUFFER commands in a DRP2 stream.
 *
 * @param stream the command stream
 * @return number of WRITE_BUFFER commands
 */
uint32_t _stream_write_buffer_count(const DvzDrp2CommandStream* stream)
{
    ANN(stream);

    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER)
            count++;
    }
    return count;
}


/**
 * Count visual-data WRITE_BUFFER commands in a DRP2 stream.
 *
 * @param stream the command stream
 * @return number of WRITE_BUFFER commands excluding per-panel common uniform uploads
 */
uint32_t _stream_visual_write_buffer_count(const DvzDrp2CommandStream* stream)
{
    ANN(stream);

    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
            cmd->u.write_buffer.size != sizeof(DvzMVP) &&
            cmd->u.write_buffer.size != sizeof(DvzSceneViewportUniform))
        {
            count++;
        }
    }
    return count;
}


/**
 * Count WRITE_BUFFER commands matching a byte range in a DRP2 stream.
 *
 * @param stream the command stream
 * @param offset expected byte offset
 * @param size expected byte size
 * @return number of matching WRITE_BUFFER commands
 */
uint32_t _stream_write_buffer_range_count(
    const DvzDrp2CommandStream* stream, uint64_t offset, uint64_t size)
{
    ANN(stream);

    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_WRITE_BUFFER &&
            cmd->u.write_buffer.offset == offset &&
            cmd->u.write_buffer.size == size)
        {
            count++;
        }
    }
    return count;
}


/**
 * Count DRAW commands in a DRP2 stream.
 *
 * @param stream the command stream
 * @return number of DRAW commands
 */
uint32_t _stream_draw_count(const DvzDrp2CommandStream* stream)
{
    ANN(stream);

    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW)
            count++;
    }
    return count;
}


/**
 * Count SET_VERTEX_BUFFER commands in a DRP2 stream.
 *
 * @param stream the command stream
 * @return number of SET_VERTEX_BUFFER commands
 */
uint32_t _stream_set_vertex_buffer_count(const DvzDrp2CommandStream* stream)
{
    ANN(stream);

    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER)
            count++;
    }
    return count;
}


uint32_t _stream_set_index_buffer_count(const DvzDrp2CommandStream* stream)
{
    ANN(stream);

    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_SET_INDEX_BUFFER)
            count++;
    }
    return count;
}


uint32_t _stream_draw_indexed_count(const DvzDrp2CommandStream* stream)
{
    ANN(stream);

    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_DRAW_INDEXED)
            count++;
    }
    return count;
}


uint32_t _stream_create_buffer_size_count(
    const DvzDrp2CommandStream* stream, uint64_t size)
{
    ANN(stream);

    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_BUFFER && cmd->u.create_buffer.size == size)
            count++;
    }
    return count;
}
