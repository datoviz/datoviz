/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WASM scene-call player exports                                                               */
/*************************************************************************************************/

/*
 * Four player-internal exports (spec: browser scene-call transport, stage 1). Packets are decoded
 * and checked in C by the scene-call session; JavaScript passes bytes only and never sees a struct
 * layout. The figure handle is the existing wrapper handle used by _dvz_wasm_api_emit_packets.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "../drp2/packet_framing.h"
#include "calls/calls.h"
#include "calls/calls_internal.h"
#include "calls/scene_calls_generated.h"
#include "scene_api_internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static DvzSceneCallSession* _calls_session(DvzWasmApiScene* scene)
{
    if (scene->calls == NULL)
        scene->calls = dvz_scene_call_session(scene->scene, NULL);
    return scene->calls;
}



/*************************************************************************************************/
/*  Exports                                                                                      */
/*************************************************************************************************/

/* Write the schema this module was built with, so the page can check it against the
   scene_call_ids.js it loaded: digest (32 bytes), capability groups (u64), Datoviz version (u64,
   major << 32 | minor << 16 | patch), generator version (u32), SessionInfo slots (u32), all
   little-endian. Returns the byte count (56), or -1 when the buffer is missing or too small. */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_scene_calls_info(uint32_t out_ptr, uint32_t capacity)
{
    if (out_ptr == 0 || capacity < DVZ_WASM_SCENE_CALLS_INFO_SIZE)
        return -1;
    uint8_t* out = (uint8_t*)(uintptr_t)out_ptr;
    memcpy(out, dvz_scene_call_schema_digest(), 32);
    dvz_packet_framing_put_u64(out + 32, dvz_scene_call_groups());
    dvz_packet_framing_put_u64(out + 40, dvz_scene_call_engine_version());
    dvz_packet_framing_put_u32(out + 48, DVZ_SC_GENERATOR_VERSION);
    dvz_packet_framing_put_u32(out + 52, DVZ_SC_SESSION_SLOTS);
    return DVZ_WASM_SCENE_CALLS_INFO_SIZE;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_scene_calls_apply(
    uint32_t scene_handle, uint32_t packet_ptr, uint32_t packet_size, uint32_t arena_ptr,
    uint32_t arena_size)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return -1;
    _clear_payload(scene);
    if (scene->scenario_active)
        return _fail(scene, "scene calls: the scene runs a compiled scenario");
    if (packet_ptr == 0 || (arena_size > 0 && arena_ptr == 0))
        return _fail(scene, "scene calls: missing packet bytes");
    DvzSceneCallSession* session = _calls_session(scene);
    if (session == NULL)
        return _fail(scene, "scene calls: session creation failed");
    if (dvz_scene_call_session_apply(
            session, (const void*)(uintptr_t)packet_ptr, packet_size,
            (const void*)(uintptr_t)arena_ptr, arena_size, &scene->report) != DVZ_OK)
    {
        scene->packet_status = -1;
        return dvz_scene_call_session_diverged(session) ? -2 : -1;
    }
    return 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_scene_calls_figure(uint32_t scene_handle, uint32_t object_id)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL || scene->calls == NULL)
        return 0;
    DvzFigure* figure = dvz_scene_call_session_figure(scene->calls, object_id);
    if (figure == NULL)
        return _fail_handle(scene, "scene calls: no live figure with this object id");
    DvzWasmApiFigure* wrapper = NULL;
    for (uint32_t i = 0; i < scene->calls_figure_count; i++)
        if (scene->calls_figures[i]->figure == figure)
            wrapper = scene->calls_figures[i];
    // Check every precondition before changing anything, so a failure leaves the previous
    // selection, its input route and the wrapper table as they were.
    if (wrapper == NULL && scene->calls_figure_count >= DVZ_WASM_SCENE_CALLS_MAX_FIGURES)
        return _fail_handle(scene, "scene calls: too many figures");
    if (wrapper == NULL && scene->wrapper_count >= DVZ_WASM_API_MAX_WRAPPERS)
        return _fail_handle(scene, "scene calls: figure wrapper registration failed");
    if (scene->gestures == NULL)
        scene->gestures = dvz_pointer_gesture_handler(scene->router);
    if (scene->gestures == NULL)
        return _fail_handle(scene, "scene calls: pointer gesture handler creation failed");
    DvzWasmApiFigure* created = NULL;
    if (wrapper == NULL)
    {
        created = (DvzWasmApiFigure*)calloc(1, sizeof(DvzWasmApiFigure));
        if (created == NULL)
            return _fail_handle(scene, "scene calls: figure wrapper allocation failed");
        created->owner = scene;
        created->figure = figure;
    }
    // Panzoom for the selected figure only; panels of other figures stop receiving input.
    if (!dvz_scene_call_session_select_figure(scene->calls, object_id, scene->router))
    {
        free(created);
        return _fail_handle(scene, "scene calls: input binding for this figure failed");
    }
    if (created != NULL)
    {
        // Capacity was checked above, so registration cannot fail here.
        (void)_remember(scene, created);
        scene->calls_figures[scene->calls_figure_count++] = created;
        wrapper = created;
    }
    uint32_t width = 0, height = 0;
    dvz_figure_size(figure, &width, &height);
    if (width > 0 && height > 0)
    {
        scene->logical_width = width;
        scene->logical_height = height;
    }
    return _handle(wrapper);
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_scene_calls_poll_view(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->calls == NULL)
        return -1;
    const void* packet = NULL;
    const void* arena = NULL;
    uint64_t packet_size = 0;
    uint64_t arena_size = 0;
    scene->calls_view_packet = NULL;
    scene->calls_view_packet_size = 0;
    scene->calls_view_arena = NULL;
    scene->calls_view_arena_size = 0;
    if (!dvz_scene_call_session_poll_view(
            scene->calls, &packet, &packet_size, &arena, &arena_size))
        return 0;
    if (packet_size > UINT32_MAX || arena_size > UINT32_MAX)
        return -1;
    scene->calls_view_packet = packet;
    scene->calls_view_packet_size = packet_size;
    scene->calls_view_arena = arena;
    scene->calls_view_arena_size = arena_size;
    return 1;
}



/*************************************************************************************************/
/*  Player input                                                                                 */
/*************************************************************************************************/

/* A click on the selected scene-call figure queues an item pick on its panel under the pointer.
   Panels of other figures never answer. The result arrives through the existing query exports and
   observation record. */
bool _scene_calls_click(DvzWasmApiScene* scene, float x, float y)
{
    if (scene == NULL || scene->calls == NULL)
        return false;
    double pos[2] = {0};
    DvzPanel* panel = dvz_scene_call_session_panel_at(scene->calls, x, y, pos);
    if (panel == NULL)
        return false;
    DvzQueryRequest request = dvz_query_request();
    request.target = DVZ_SCENE_TARGET_ITEM;
    request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
    request.request_id = DVZ_WASM_SCENE_CALLS_PICK_REQUEST_ID;
    return dvz_panel_query_px(panel, pos[0], pos[1], &request) == DVZ_OK;
}
