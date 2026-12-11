/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WASM scene-call player exports                                                               */
/*************************************************************************************************/

/*
 * Three player-internal exports (spec: browser scene-call transport, stage 1). Packets are decoded
 * and checked in C by the scene-call session; JavaScript passes bytes only and never sees a struct
 * layout. The figure handle is the existing wrapper handle used by _dvz_wasm_api_emit_packets.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "calls/calls.h"
#include "calls/calls_internal.h"
#include "datoviz/controller/panzoom.h"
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



/* Bind one panzoom controller per scene-call panel, as the native GSP session does per panel. */
static bool _calls_bind_panzoom(DvzWasmApiScene* scene)
{
    uint32_t size[2] = {0};
    if (!dvz_scene_call_session_logical_size(scene->calls, size))
        return false;
    const uint32_t count = dvz_scene_call_session_object_count(scene->calls);
    for (uint32_t id = 1; id <= count; id++)
    {
        uint32_t type = 0;
        DvzPanel* panel = (DvzPanel*)dvz_scene_call_session_object(scene->calls, id, &type);
        if (panel == NULL || type != DVZ_SC_OBJ_PANEL)
            continue;
        DvzPanzoomDesc desc = dvz_panzoom_desc();
        desc.width = (float)size[0];
        desc.height = (float)size[1];
        DvzController* controller = dvz_panzoom(scene->scene, &desc);
        if (controller == NULL)
            return false;
        if (dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) != 0 ||
            dvz_panel_connect_input(panel, scene->router) != 0)
            return false;
    }
    if (scene->gestures == NULL)
        scene->gestures = dvz_pointer_gesture_handler(scene->router);
    return scene->gestures != NULL;
}



/*************************************************************************************************/
/*  Exports                                                                                      */
/*************************************************************************************************/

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
    for (uint32_t i = 0; i < scene->calls_figure_count; i++)
        if (scene->calls_figures[i]->figure == figure)
            return _handle(scene->calls_figures[i]);
    if (scene->calls_figure_count >= DVZ_WASM_SCENE_CALLS_MAX_FIGURES)
        return _fail_handle(scene, "scene calls: too many figures");
    DvzWasmApiFigure* wrapper = (DvzWasmApiFigure*)calloc(1, sizeof(DvzWasmApiFigure));
    if (wrapper == NULL)
        return _fail_handle(scene, "scene calls: figure wrapper allocation failed");
    wrapper->owner = scene;
    wrapper->figure = figure;
    if (!_remember(scene, wrapper))
    {
        free(wrapper);
        return _fail_handle(scene, "scene calls: figure wrapper registration failed");
    }
    if (scene->calls_figure_count == 0 && !_calls_bind_panzoom(scene))
        return _fail_handle(scene, "scene calls: panzoom binding failed");
    scene->calls_figures[scene->calls_figure_count++] = wrapper;
    uint32_t size[2] = {0};
    if (dvz_scene_call_session_logical_size(scene->calls, size) && size[0] > 0 && size[1] > 0)
    {
        scene->logical_width = size[0];
        scene->logical_height = size[1];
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

/* A click on a scene-call figure queues an item pick on the panel under the pointer. The result
   arrives through the existing query exports and observation record. */
bool _scene_calls_click(DvzWasmApiScene* scene, float x, float y)
{
    if (scene == NULL || scene->calls == NULL)
        return false;
    const uint32_t count = dvz_scene_call_session_object_count(scene->calls);
    for (uint32_t id = 1; id <= count; id++)
    {
        uint32_t type = 0;
        DvzPanel* panel = (DvzPanel*)dvz_scene_call_session_object(scene->calls, id, &type);
        if (panel == NULL || type != DVZ_SC_OBJ_PANEL)
            continue;
        DvzRect rect = {0};
        if (!dvz_panel_inner_rect_px(panel, &rect) || x < rect.x || y < rect.y ||
            x >= rect.x + rect.width || y >= rect.y + rect.height)
            continue;
        double pos[2] = {0};
        if (!dvz_panel_transform_point(
                panel, DVZ_PANEL_COORD_FIGURE_PX, DVZ_PANEL_COORD_PANEL_PX,
                (const double[2]){x, y}, pos))
            continue;
        DvzQueryRequest request = dvz_query_request();
        request.target = DVZ_SCENE_TARGET_ITEM;
        request.hit_policy = DVZ_QUERY_HIT_FRONTMOST;
        request.request_id = DVZ_WASM_SCENE_CALLS_PICK_REQUEST_ID;
        return dvz_panel_query_px(panel, pos[0], pos[1], &request) == DVZ_OK;
    }
    return false;
}
