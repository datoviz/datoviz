/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WASM scene bridge object wrappers                                                            */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "scene_api_internal.h"
#include "_alloc.h"
#include "domain/field_internal.h"
#ifdef __EMSCRIPTEN__
#include <emscripten/heap.h>
#endif



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_scene(uint32_t width, uint32_t height)
{
    if (width == 0)
        width = 640;
    if (height == 0)
        height = 640;

    // Embedded aligned matrices can require 16 bytes even on an 8-byte wasm32 heap.
    DvzWasmApiScene* scene = dvz_aligned_alloc(_Alignof(DvzWasmApiScene), sizeof(DvzWasmApiScene));
    if (scene == NULL)
        return 0;
    dvz_memset(scene, sizeof(*scene), 0, sizeof(*scene));
    dvz_diagnostic_report_init(&scene->report);
    scene->caps = _wasm_capability_snapshot();
    scene->width = width;
    scene->height = height;
    scene->logical_width = width;
    scene->logical_height = height;
    scene->device_scale_x = 1.0f;
    scene->device_scale_y = 1.0f;
    scene->color_format = DVZ_FORMAT_R8G8B8A8_UNORM;
    scene->scene = dvz_scene();
    scene->router = dvz_input_router();
    if (scene->scene == NULL || scene->router == NULL || !_ensure_query_emitter(scene->scene))
    {
        if (scene->router != NULL)
            dvz_input_router_destroy(scene->router);
        if (scene->scene != NULL)
            dvz_scene_destroy(scene->scene);
        dvz_aligned_free(scene);
        return 0;
    }
    return _handle(scene);
}



EMSCRIPTEN_KEEPALIVE
void dvz_wasm_api_scene_destroy(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL)
        return;
    _clear_query(scene);
    _clear_payload(scene);
    if (scene->scenario_active && scene->scenario_spec.destroy != NULL)
    {
        scene->scenario_spec.destroy(&scene->scenario_ctx, scene->scenario_user);
        scene->scenario_user = NULL;
        scene->scenario_active = false;
    }
    if (scene->gestures != NULL)
    {
        dvz_pointer_gesture_handler_destroy(scene->gestures);
        scene->gestures = NULL;
    }
    if (scene->router != NULL)
    {
        dvz_input_router_destroy(scene->router);
        scene->router = NULL;
    }
    if (scene->calls != NULL)
    {
        dvz_scene_call_session_destroy(scene->calls);
        scene->calls = NULL;
    }
    if (scene->scene != NULL)
    {
        dvz_scene_destroy(scene->scene);
        scene->scene = NULL;
    }
    for (uint32_t i = 0; i < scene->wrapper_count; i++)
        free(scene->wrappers[i]);
    dvz_aligned_free(scene);
}
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_figure(uint32_t scene_handle, uint32_t width, uint32_t height)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return 0;
    if (width == 0)
        width = scene->width;
    if (height == 0)
        height = scene->height;
    _clear_payload(scene);
    DvzWasmApiFigure* figure = (DvzWasmApiFigure*)calloc(1, sizeof(DvzWasmApiFigure));
    if (figure == NULL)
        return _fail_handle(scene, "WASM figure wrapper allocation failed");
    figure->owner = scene;
    figure->figure = dvz_figure(scene->scene, width, height, 0);
    if (figure->figure == NULL || !_remember(scene, figure))
    {
        free(figure);
        return _fail_handle(scene, "WASM figure creation failed");
    }
    scene->logical_width = width;
    scene->logical_height = height;
    return _handle(figure);
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_panel_full(uint32_t figure_handle)
{
    DvzWasmApiFigure* figure = _figure(figure_handle);
    if (figure == NULL || figure->owner == NULL || figure->figure == NULL)
        return 0;
    _clear_payload(figure->owner);
    DvzWasmApiPanel* panel = (DvzWasmApiPanel*)calloc(1, sizeof(DvzWasmApiPanel));
    if (panel == NULL)
        return _fail_handle(figure->owner, "WASM panel wrapper allocation failed");
    panel->owner = figure->owner;
    panel->panel = dvz_panel_full(figure->figure);
    if (panel->panel == NULL || !_remember(figure->owner, panel))
    {
        free(panel);
        return _fail_handle(figure->owner, "WASM panel creation failed");
    }
    return _handle(panel);
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_light(
    uint32_t scene_handle, uint32_t type, float color_r, float color_g, float color_b,
    float intensity, float direction_x, float direction_y, float direction_z)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return 0;
    _clear_payload(scene);
    DvzWasmApiLight* light = (DvzWasmApiLight*)calloc(1, sizeof(DvzWasmApiLight));
    if (light == NULL)
        return _fail_handle(scene, "WASM light wrapper allocation failed");
    DvzLightDesc desc = dvz_light_desc((DvzLightType)type);
    desc.color[0] = color_r;
    desc.color[1] = color_g;
    desc.color[2] = color_b;
    desc.intensity = intensity;
    desc.direction[0] = direction_x;
    desc.direction[1] = direction_y;
    desc.direction[2] = direction_z;
    light->owner = scene;
    light->light = dvz_light(scene->scene, &desc);
    if (light->light == NULL || !_remember(scene, light))
    {
        if (light->light != NULL)
            dvz_light_destroy(light->light);
        free(light);
        return _fail_handle(scene, "WASM light creation failed");
    }
    return _handle(light);
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_set_lights(
    uint32_t panel_handle, const uint32_t* light_handles, uint32_t count)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    if (panel == NULL || panel->owner == NULL || panel->panel == NULL)
        return -1;
    if (count > DVZ_SCENE_MAX_PANEL_LIGHTS || (count > 0 && light_handles == NULL))
        return _fail(panel->owner, "invalid WASM panel light set");
    DvzLight* lights[DVZ_SCENE_MAX_PANEL_LIGHTS] = {0};
    for (uint32_t i = 0; i < count; i++)
    {
        DvzWasmApiLight* light = _light(light_handles[i]);
        if (light == NULL || light->owner != panel->owner || light->light == NULL)
            return _fail(panel->owner, "invalid WASM light handle");
        lights[i] = light->light;
    }
    _clear_payload(panel->owner);
    return dvz_panel_set_lights(panel->panel, lights, count) == DVZ_OK
               ? 0
               : _fail(panel->owner, "WASM panel light assignment failed");
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_reset_lights(uint32_t panel_handle)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    if (panel == NULL || panel->owner == NULL || panel->panel == NULL)
        return -1;
    _clear_payload(panel->owner);
    return dvz_panel_reset_lights(panel->panel) == DVZ_OK
               ? 0
               : _fail(panel->owner, "WASM panel light reset failed");
}



/**
 * Allocate a visual wrapper on the same heap used for the scene wrapper list.
 *
 * @param scene owner of the handle
 * @return the wrapper or NULL on allocation failure
 */
static DvzWasmApiVisual* _allocate_visual_wrapper(DvzWasmApiScene* scene)
{
    DvzWasmApiVisual* visual = (DvzWasmApiVisual*)calloc(1, sizeof(DvzWasmApiVisual));
    if (visual == NULL)
        return NULL;
    visual->owner = scene;
    return visual;
}



/**
 * Release a visual wrapper that was never registered with the scene.
 *
 * @param visual unregistered handle
 */
static void _release_visual_wrapper(DvzWasmApiVisual* visual)
{
    free(visual);
}



#ifdef __EMSCRIPTEN__



/**
 * Validate a wasm32 address and byte span before accessing an input array.
 *
 * @param address linear memory address
 * @param count item count
 * @param stride bytes per item
 * @param alignment required address alignment
 * @return whether the full nonempty span lies in linear memory
 */
static bool _surface_span(uint32_t address, uint32_t count, size_t stride, size_t alignment)
{
    size_t bytes = emscripten_get_heap_size();
    return address && address % alignment == 0 && address < bytes && count &&
           count <= (bytes - address) / stride;
}



/**
 * Create a joined surface visual from borrowed, contiguous wasm32 input arrays.
 *
 * @param scene_handle live scene handle
 * @param count quad count
 * @param positions four cyclic float32 triples per face
 * @param fills one RGBA8 fill per face
 * @param edges one RGBA8 edge per face
 * @param widths one float32 framebuffer width per face
 * @param join path join
 * @param miter_limit maximum miter length in half-widths
 * @return visual handle or zero on failure
 */
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_surface_quads(
    uint32_t scene_handle, uint32_t count, uint32_t positions, uint32_t fills, uint32_t edges,
    uint32_t widths, uint32_t join, float miter_limit)
{
    if (!_surface_span(scene_handle, 1, sizeof(DvzWasmApiScene), _Alignof(DvzWasmApiScene)))
        return 0;
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (!scene->scene)
        return 0;
    if (count > 65536 || scene->wrapper_count >= DVZ_WASM_API_MAX_WRAPPERS ||
        !_surface_span(positions, count, 4 * sizeof(vec3), _Alignof(float)) ||
        !_surface_span(fills, count, sizeof(DvzColor), _Alignof(DvzColor)) ||
        !_surface_span(edges, count, sizeof(DvzColor), _Alignof(DvzColor)) ||
        !_surface_span(widths, count, sizeof(float), _Alignof(float)))
        return _fail_handle(scene, "invalid WASM surface quad input span or count");
    DvzWasmApiVisual* visual = _allocate_visual_wrapper(scene);
    if (!visual)
        return _fail_handle(scene, "WASM surface wrapper allocation failed");
    visual->visual = dvz_surface_quads(
        scene->scene, (const vec3*)(uintptr_t)positions, (const DvzColor*)(uintptr_t)fills,
        (const DvzColor*)(uintptr_t)edges, (const float*)(uintptr_t)widths, (DvzPathJoin)join,
        miter_limit, count);
    if (!visual->visual || !_remember(scene, visual))
    {
        if (visual->visual)
            dvz_visual_destroy(visual->visual);
        _release_visual_wrapper(visual);
        return _fail_handle(scene, "invalid or unsupported WASM surface quads");
    }
    _clear_payload(scene);
    return _handle(visual);
}



/**
 * Copy one closed rectangle paint from borrowed wasm32 arrays.
 *
 * @param scene_handle live scene handle
 * @param corners four consecutive float32 xy pairs in authored order
 * @param rgba straight RGBA8 stroke color
 * @param width_px full logical pixel width
 * @return visual handle or zero on failure
 */
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_path_rectangle(
    uint32_t scene_handle, uint32_t corners, uint32_t rgba, float width_px)
{
    if (!_surface_span(scene_handle, 1, sizeof(DvzWasmApiScene), _Alignof(DvzWasmApiScene)))
        return 0;
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (!scene->scene)
        return 0;
    if (scene->wrapper_count >= DVZ_WASM_API_MAX_WRAPPERS ||
        !_surface_span(corners, 4, sizeof(vec2), _Alignof(float)) ||
        !_surface_span(rgba, 1, sizeof(DvzColor), _Alignof(DvzColor)))
        return _fail_handle(scene, "invalid WASM rectangle input span");
    DvzWasmApiVisual* visual = _allocate_visual_wrapper(scene);
    if (!visual)
        return _fail_handle(scene, "WASM rectangle wrapper allocation failed");
    visual->visual = dvz_path_rectangle(
        scene->scene, (const vec2*)(uintptr_t)corners, *(const DvzColor*)(uintptr_t)rgba, width_px,
        4);
    if (!visual->visual || !_remember(scene, visual))
    {
        if (visual->visual)
            dvz_visual_destroy(visual->visual);
        _release_visual_wrapper(visual);
        return _fail_handle(scene, "invalid or unsupported WASM rectangle");
    }
    _clear_payload(scene);
    return _handle(visual);
}
#endif



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_visual(uint32_t scene_handle, uint32_t visual_type, uint32_t flags)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return 0;
    _clear_payload(scene);
    DvzWasmApiVisual* visual = _allocate_visual_wrapper(scene);
    if (!visual)
        return _fail_handle(scene, "WASM visual wrapper allocation failed");
    switch (visual_type)
    {
    case DVZ_WASM_VISUAL_POINT:
        visual->visual = dvz_point(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_PIXEL:
        visual->visual = dvz_pixel(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_MARKER:
        visual->visual = dvz_marker(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_SEGMENT:
        visual->visual = dvz_segment(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_PATH:
        visual->visual = dvz_path(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_PRIMITIVE:
        visual->visual = dvz_primitive(scene->scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, flags);
        break;
    case DVZ_WASM_VISUAL_IMAGE:
        visual->visual = dvz_image(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_MESH:
        visual->visual = dvz_mesh(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_GLYPH:
        visual->visual = dvz_glyph(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_SPHERE:
        visual->visual = dvz_sphere(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_TEXT:
        visual->visual = _scene_text_visual(scene->scene, flags);
        break;
    case DVZ_WASM_VISUAL_LABELS:
        visual->visual = dvz_labels(scene->scene, flags);
        break;
    default:
        _release_visual_wrapper(visual);
        return _fail_handle(scene, "unsupported WASM visual type");
        break;
    }
    if (visual->visual == NULL || !_remember(scene, visual))
    {
        _release_visual_wrapper(visual);
        return _fail_handle(scene, "WASM visual creation failed");
    }
    return _handle(visual);
}



EMSCRIPTEN_KEEPALIVE
uint32_t
dvz_wasm_api_buffer(uint32_t scene_handle, uint32_t usage, uint32_t stride, uint32_t byte_size)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return 0;
    if (usage == 0 || stride == 0)
        return _fail_handle(scene, "invalid WASM scene buffer descriptor");
    _clear_payload(scene);

    DvzWasmApiBuffer* buffer = (DvzWasmApiBuffer*)calloc(1, sizeof(DvzWasmApiBuffer));
    if (buffer == NULL)
        return _fail_handle(scene, "WASM scene buffer wrapper allocation failed");
    buffer->owner = scene;
    DvzSceneBufferDesc desc = dvz_scene_buffer_desc();
    desc.usage = usage;
    desc.stride = stride;
    desc.byte_size = byte_size;
    buffer->buffer = dvz_scene_buffer(scene->scene, &desc);
    if (buffer->buffer == NULL || !_remember(scene, buffer))
    {
        free(buffer);
        return _fail_handle(scene, "WASM scene buffer creation failed");
    }
    return _handle(buffer);
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_buffer_set_data(uint32_t buffer_handle, const void* data, uint32_t byte_size)
{
    DvzWasmApiBuffer* buffer = _buffer(buffer_handle);
    if (buffer == NULL || buffer->owner == NULL || buffer->buffer == NULL || data == NULL ||
        byte_size == 0)
    {
        return _fail(buffer != NULL ? buffer->owner : NULL, "invalid WASM scene buffer upload");
    }
    _clear_payload(buffer->owner);
    if (dvz_scene_buffer_set_data(buffer->buffer, data, byte_size) != DVZ_OK)
    {
        char diagnostic[DVZ_SCENE_DIAGNOSTIC_SIZE];
        int ret = snprintf(
            diagnostic, sizeof(diagnostic), "WASM scene buffer upload failed: byte_size=%u",
            byte_size);
        if (ret < 0 || (size_t)ret >= sizeof(diagnostic))
            return _fail(buffer->owner, "WASM scene buffer upload failed");
        return _fail(buffer->owner, diagnostic);
    }
    return 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_controller(uint32_t scene_handle, uint32_t controller_type)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return 0;
    _clear_payload(scene);
    DvzWasmApiController* controller =
        (DvzWasmApiController*)calloc(1, sizeof(DvzWasmApiController));
    if (controller == NULL)
        return _fail_handle(scene, "WASM controller wrapper allocation failed");
    controller->owner = scene;
    switch ((DvzControllerType)controller_type)
    {
    case DVZ_CONTROLLER_TYPE_PANZOOM:
        controller->controller = dvz_panzoom(scene->scene, NULL);
        break;
    case DVZ_CONTROLLER_TYPE_ARCBALL:
        controller->controller = dvz_arcball(scene->scene, NULL);
        break;
    case DVZ_CONTROLLER_TYPE_TURNTABLE:
        controller->controller = dvz_turntable(scene->scene, NULL);
        break;
    default:
        free(controller);
        return _fail_handle(scene, "unsupported WASM controller type");
        break;
    }
    if (controller->controller == NULL || !_remember(scene, controller))
    {
        free(controller);
        return _fail_handle(scene, "WASM controller creation failed");
    }
    return _handle(controller);
}



/*************************************************************************************************/
/*  Mutators                                                                                     */
/*************************************************************************************************/

EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_add_visual(uint32_t panel_handle, uint32_t visual_handle)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (panel == NULL || visual == NULL || panel->owner == NULL || visual->owner != panel->owner ||
        panel->panel == NULL || visual->visual == NULL)
    {
        DvzWasmApiScene* owner = panel != NULL    ? panel->owner
                                 : visual != NULL ? visual->owner
                                                  : NULL;
        return _fail(owner, "invalid WASM panel/visual handle");
    }
    _clear_payload(panel->owner);
    if (dvz_panel_add_visual(panel->panel, visual->visual, NULL) != 0)
        return _fail(panel->owner, "WASM panel add visual failed");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_bind_controller(
    uint32_t panel_handle, uint32_t controller_handle, uint32_t dims)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    DvzWasmApiController* controller = _controller(controller_handle);
    if (panel == NULL || controller == NULL || panel->owner == NULL ||
        controller->owner != panel->owner || panel->panel == NULL ||
        controller->controller == NULL)
    {
        DvzWasmApiScene* owner = panel != NULL        ? panel->owner
                                 : controller != NULL ? controller->owner
                                                      : NULL;
        return _fail(owner, "invalid WASM panel/controller handle");
    }
    _clear_payload(panel->owner);
    if (dvz_panel_bind_controller(panel->panel, controller->controller, (DvzDimMask)dims) != 0)
        return _fail(panel->owner, "WASM panel bind controller failed");
    if (dvz_panel_connect_input(panel->panel, panel->owner->router) != 0)
        return _fail(panel->owner, "WASM panel input connection failed");
    if (panel->owner->gestures == NULL)
    {
        panel->owner->gestures = dvz_pointer_gesture_handler(panel->owner->router);
        if (panel->owner->gestures == NULL)
            return _fail(panel->owner, "WASM pointer gesture setup failed");
    }
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_set_camera(
    uint32_t panel_handle, float eye_x, float eye_y, float eye_z, float target_x, float target_y,
    float target_z, float fov_y, float near, float far)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    if (panel == NULL || panel->owner == NULL || panel->panel == NULL)
        return _fail(panel != NULL ? panel->owner : NULL, "invalid WASM panel handle");
    _clear_payload(panel->owner);
    DvzCameraDesc desc = dvz_camera_desc();
    desc.view.eye[0] = eye_x;
    desc.view.eye[1] = eye_y;
    desc.view.eye[2] = eye_z;
    desc.view.target[0] = target_x;
    desc.view.target[1] = target_y;
    desc.view.target[2] = target_z;
    desc.projection.fov_y = fov_y;
    desc.projection.near_clip = near;
    desc.projection.far_clip = far;
    if (dvz_panel_set_camera_desc(panel->panel, &desc) != 0)
        return _fail(panel->owner, "WASM panel camera setup failed");
    return 0;
}



/**
 * Set explicit perspective bounds on an existing WASM panel camera.
 *
 * @param panel_handle panel wrapper handle
 * @param left left near-plane bound
 * @param right right near-plane bound
 * @param bottom bottom near-plane bound
 * @param top top near-plane bound
 * @param near near clipping distance
 * @param far far clipping distance
 * @return zero on success, negative on invalid camera or bounds
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_set_perspective_bounds(
    uint32_t panel_handle, float left, float right, float bottom, float top, float near, float far)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    if (panel == NULL || panel->owner == NULL || panel->panel == NULL)
        return _fail(panel != NULL ? panel->owner : NULL, "invalid WASM panel handle");
    DvzCamera* camera = dvz_panel_camera(panel->panel);
    if (camera == NULL)
        return _fail(panel->owner, "WASM perspective bounds require an existing panel camera");
    if (dvz_camera_set_perspective_bounds(camera, left, right, bottom, top, near, far) != DVZ_OK)
        return _fail(panel->owner, "invalid WASM perspective bounds");
    _clear_payload(panel->owner);
    return 0;
}



/**
 * Copy six active perspective bounds to caller-owned WASM memory.
 *
 * @param panel_handle panel wrapper handle
 * @param out_bounds space for left, right, bottom, top, near and far
 * @return zero on success, negative when bounds are inactive or output is NULL
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_get_perspective_bounds(uint32_t panel_handle, float* out_bounds)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    if (panel == NULL || panel->owner == NULL || panel->panel == NULL || out_bounds == NULL)
        return _fail(panel != NULL ? panel->owner : NULL, "invalid WASM perspective bounds query");
    DvzCamera* camera = dvz_panel_camera(panel->panel);
    if (camera == NULL || dvz_camera_get_perspective_bounds(
            camera, &out_bounds[0], &out_bounds[1], &out_bounds[2], &out_bounds[3],
            &out_bounds[4], &out_bounds[5]) != DVZ_OK)
        return _fail(panel->owner, "WASM perspective bounds are inactive");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_panel_set_domain(uint32_t panel_handle, uint32_t dim, double min, double max)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    if (panel == NULL || panel->owner == NULL || panel->panel == NULL)
        return _fail(panel != NULL ? panel->owner : NULL, "invalid WASM panel handle");
    if (dim != DVZ_DIM_X && dim != DVZ_DIM_Y)
        return _fail(panel->owner, "unsupported WASM panel domain dimension");
    _clear_payload(panel->owner);
    if (dvz_panel_set_domain(panel->panel, (DvzDim)dim, min, max) != 0)
        return _fail(panel->owner, "WASM panel domain setup failed");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_panel_axis(uint32_t panel_handle, uint32_t dim)
{
    DvzWasmApiPanel* panel = _panel(panel_handle);
    if (panel == NULL || panel->owner == NULL || panel->panel == NULL)
        return _fail_handle(panel != NULL ? panel->owner : NULL, "invalid WASM panel handle");
    if (dim != DVZ_DIM_X && dim != DVZ_DIM_Y)
        return _fail_handle(panel->owner, "unsupported WASM panel axis dimension");
    _clear_payload(panel->owner);
    DvzWasmApiAxis* axis = (DvzWasmApiAxis*)calloc(1, sizeof(DvzWasmApiAxis));
    if (axis == NULL)
        return _fail_handle(panel->owner, "WASM axis wrapper allocation failed");
    axis->owner = panel->owner;
    axis->axis = dvz_panel_axis(panel->panel, (DvzDim)dim);
    if (axis->axis != NULL)
    {
        DvzAxisStyle style = dvz_axis_style();
        style.text_renderer = DVZ_TEXT_RENDERER_SMALL_BITMAP_ATLAS;
        (void)dvz_axis_set_style(axis->axis, &style);
    }
    if (axis->axis == NULL || !_remember(panel->owner, axis))
    {
        free(axis);
        return _fail_handle(panel->owner, "WASM panel axis creation failed");
    }
    return _handle(axis);
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axis_set_visible(uint32_t axis_handle, uint32_t visible)
{
    DvzWasmApiAxis* axis = _axis(axis_handle);
    if (axis == NULL || axis->owner == NULL || axis->axis == NULL)
        return _fail(axis != NULL ? axis->owner : NULL, "invalid WASM axis handle");
    _clear_payload(axis->owner);
    if (dvz_axis_set_visible(axis->axis, visible != 0) != DVZ_OK)
        return _fail(axis->owner, "WASM axis visibility update failed");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axis_set_grid(uint32_t axis_handle, uint32_t visible)
{
    DvzWasmApiAxis* axis = _axis(axis_handle);
    if (axis == NULL || axis->owner == NULL || axis->axis == NULL)
        return _fail(axis != NULL ? axis->owner : NULL, "invalid WASM axis handle");
    _clear_payload(axis->owner);
    if (dvz_axis_set_grid(axis->axis, visible != 0) != DVZ_OK)
        return _fail(axis->owner, "WASM axis grid update failed");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axis_set_label(uint32_t axis_handle, const char* label)
{
    DvzWasmApiAxis* axis = _axis(axis_handle);
    if (axis == NULL || axis->owner == NULL || axis->axis == NULL || label == NULL)
        return _fail(axis != NULL ? axis->owner : NULL, "invalid WASM axis label");
    _clear_payload(axis->owner);
    if (dvz_axis_set_label(axis->axis, label) != DVZ_OK)
        return _fail(axis->owner, "WASM axis label update failed");
    return 0;
}



/* Trusted low-level FFI only: callers supply a live axis handle and complete, naturally
 * aligned wasm32 records. These wrappers do not validate untrusted memory spans. Host-controlled
 * transport must validate/bound/align records and live handles before calling. A NULL spec clears
 * calendar authority without reading input. No callbacks or scene-call IDs are accepted. */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axis_set_calendar(
    uint32_t axis_handle, const DvzCalendarTickSpec* spec,
    const DvzCalendarResolverInput* input)
{
    DvzWasmApiAxis* axis = _axis(axis_handle);
    if (axis == NULL || axis->owner == NULL || axis->axis == NULL)
        return DVZ_CALENDAR_INVALID;
    DvzResult status = dvz_axis_set_calendar(axis->axis, spec, input);
    if (status == DVZ_OK)
        _clear_payload(axis->owner);
    return status;
}

EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axis_calendar_readings(uint32_t axis_handle, DvzCalendarReadings* readings)
{
    DvzWasmApiAxis* axis = _axis(axis_handle);
    if (axis == NULL || axis->owner == NULL || axis->axis == NULL)
        return DVZ_CALENDAR_INVALID;
    return dvz_axis_calendar_readings(axis->axis, readings);
}


EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_axis_set_plot_margins(
    uint32_t axis_handle, float left, float right, float bottom, float top)
{
    DvzWasmApiAxis* axis = _axis(axis_handle);
    if (axis == NULL || axis->owner == NULL || axis->axis == NULL)
        return _fail(axis != NULL ? axis->owner : NULL, "invalid WASM axis handle");
    _clear_payload(axis->owner);
    if (dvz_axis_set_plot_margins(axis->axis, left, right, bottom, top) != DVZ_OK)
        return _fail(axis->owner, "WASM axis plot margins update failed");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_arcball_initial(
    uint32_t controller_handle, float angle_x, float angle_y, float angle_z)
{
    DvzWasmApiController* controller = _controller(controller_handle);
    if (controller == NULL || controller->owner == NULL || controller->controller == NULL)
        return _fail(
            controller != NULL ? controller->owner : NULL, "invalid WASM controller handle");
    DvzArcball* arcball = dvz_controller_arcball(controller->controller);
    if (arcball == NULL)
        return _fail(controller->owner, "WASM controller is not an arcball");
    _clear_payload(controller->owner);
    dvz_arcball_initial(arcball, (vec3){angle_x, angle_y, angle_z});
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_f32(
    uint32_t visual_handle, const char* attr, const float* data, uint32_t item_count)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL || attr == NULL ||
        data == NULL || item_count == 0)
    {
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM f32 visual upload");
    }
    _clear_payload(visual->owner);
    if (dvz_visual_set_data(visual->visual, attr, data, item_count) != 0)
        return _fail_upload(visual->owner, "f32", attr, item_count);
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_rgba8(
    uint32_t visual_handle, const char* attr, const uint8_t* data, uint32_t item_count)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL || attr == NULL ||
        data == NULL || item_count == 0)
    {
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM rgba8 visual upload");
    }
    _clear_payload(visual->owner);
    if (dvz_visual_set_data(visual->visual, attr, data, item_count) != 0)
        return _fail_upload(visual->owner, "rgba8", attr, item_count);
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_u32(
    uint32_t visual_handle, const char* attr, const uint32_t* data, uint32_t item_count)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL || attr == NULL ||
        data == NULL || item_count == 0)
    {
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM u32 visual upload");
    }
    _clear_payload(visual->owner);
    if (dvz_visual_set_data(visual->visual, attr, data, item_count) != 0)
        return _fail_upload(visual->owner, "u32", attr, item_count);
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_strings(
    uint32_t visual_handle, const char* attr, const char* const* strings, uint32_t item_count)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL || attr == NULL ||
        strings == NULL || item_count == 0)
    {
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM string visual upload");
    }
    for (uint32_t i = 0; i < item_count; i++)
    {
        if (strings[i] == NULL)
            return _fail(visual->owner, "invalid WASM string visual upload");
    }
    _clear_payload(visual->owner);
    if (dvz_visual_set_strings(visual->visual, attr, strings, item_count) != 0)
    {
        char diagnostic[DVZ_SCENE_DIAGNOSTIC_SIZE];
        int ret = snprintf(
            diagnostic, sizeof(diagnostic),
            "WASM string visual upload failed: attr=%s item_count=%u",
            attr != NULL ? attr : "<null>", item_count);
        if (ret < 0 || (size_t)ret >= sizeof(diagnostic))
            return _fail(visual->owner, "WASM string visual upload failed");
        return _fail(visual->owner, diagnostic);
    }
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_attr_buffer(
    uint32_t visual_handle, const char* attr, uint32_t buffer_handle, uint32_t byte_offset,
    uint32_t item_count)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    DvzWasmApiBuffer* buffer = _buffer(buffer_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL || attr == NULL ||
        buffer == NULL || buffer->owner == NULL || buffer->buffer == NULL ||
        buffer->owner != visual->owner || item_count == 0)
    {
        return _fail(
            visual != NULL ? visual->owner : NULL, "invalid WASM visual attribute buffer bind");
    }
    _clear_payload(visual->owner);
    if (dvz_visual_set_attr_buffer(
            visual->visual, attr, buffer->buffer, byte_offset, item_count) != DVZ_OK)
    {
        char diagnostic[DVZ_SCENE_DIAGNOSTIC_SIZE];
        int ret = snprintf(
            diagnostic, sizeof(diagnostic),
            "WASM visual attribute buffer bind failed: attr=%s item_count=%u",
            attr != NULL ? attr : "<null>", item_count);
        if (ret < 0 || (size_t)ret >= sizeof(diagnostic))
            return _fail(visual->owner, "WASM visual attribute buffer bind failed");
        return _fail(visual->owner, diagnostic);
    }
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_texture_rgba8(
    uint32_t visual_handle, const uint8_t* rgba, uint32_t width, uint32_t height)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL || rgba == NULL ||
        width == 0 || height == 0)
    {
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM RGBA8 texture upload");
    }
    _clear_payload(visual->owner);
    if (_scene_visual_set_texture_rgba8(
            visual->visual, (const uint8_t*)rgba, width, height,
            (DvzSize)width * height * 4u) != 0)
    {
        char diagnostic[DVZ_SCENE_DIAGNOSTIC_SIZE];
        int ret = snprintf(
            diagnostic, sizeof(diagnostic), "WASM RGBA8 texture upload failed: %ux%u", width,
            height);
        if (ret < 0 || (size_t)ret >= sizeof(diagnostic))
            return _fail(visual->owner, "WASM RGBA8 texture upload failed");
        return _fail(visual->owner, diagnostic);
    }
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_labels_s32(
    uint32_t visual_handle, const int32_t* values, uint32_t width, uint32_t height,
    const int32_t* category_ids, const uint8_t* colors_rgba, uint32_t category_count)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->owner->scene == NULL ||
        visual->visual == NULL || values == NULL || category_ids == NULL || colors_rgba == NULL ||
        width == 0 || height == 0 || category_count == 0)
    {
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM S32 labels upload");
    }
    if (dvz_labels_state(visual->visual) == NULL)
        return _fail(visual->owner, "WASM S32 labels upload requires a labels visual");
    _clear_payload(visual->owner);

    DvzSampledFieldDesc field_desc = dvz_sampled_field_desc();
    field_desc.dim = DVZ_FIELD_DIM_2D;
    field_desc.format = DVZ_FIELD_FORMAT_R32_SINT;
    field_desc.semantic = DVZ_FIELD_SEMANTIC_LABEL;
    field_desc.color_role = DVZ_COLOR_ROLE_DATA;
    field_desc.width = width;
    field_desc.height = height;
    field_desc.depth = 1;

    DvzSampledField* field = dvz_sampled_field(visual->owner->scene, &field_desc);
    if (field == NULL)
        return _fail(visual->owner, "WASM S32 labels field creation failed");

    DvzFieldDataView view = {DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView)};
    view.data = values;
    view.bytes_per_row = (uint64_t)width * sizeof(int32_t);
    view.rows_per_image = height;
    if (dvz_sampled_field_set_data(field, &view) != DVZ_OK)
        return _fail(visual->owner, "WASM S32 labels field upload failed");
    if (dvz_visual_set_field(visual->visual, "field", field) != DVZ_OK)
        return _fail(visual->owner, "WASM S32 labels field bind failed");

    DvzScale* scale = dvz_scale(
        visual->owner->scene,
        &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CATEGORICAL});
    if (scale == NULL)
        return _fail(visual->owner, "WASM S32 labels scale creation failed");

    DvzScaleCategory* categories =
        (DvzScaleCategory*)calloc(category_count, sizeof(DvzScaleCategory));
    if (categories == NULL)
        return _fail(visual->owner, "WASM S32 labels category allocation failed");
    for (uint32_t i = 0; i < category_count; i++)
    {
        categories[i].category_id = category_ids[i];
        categories[i].order = i;
        categories[i].color = dvz_color_rgba(
            colors_rgba[4 * i + 0], colors_rgba[4 * i + 1], colors_rgba[4 * i + 2],
            colors_rgba[4 * i + 3]);
    }
    bool ok = dvz_scale_set_categories(scale, categories, category_count) == DVZ_OK;
    free(categories);
    if (!ok)
        return _fail(visual->owner, "WASM S32 labels categories failed");
    if (dvz_visual_set_scale(visual->visual, "labels", scale) != 0)
        return _fail(visual->owner, "WASM S32 labels scale bind failed");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_material(
    uint32_t visual_handle, uint32_t model, float opacity, float base_r, float base_g,
    float base_b, float base_a, float ambient, float diffuse, float specular, float shininess,
    float roughness, float standard_specular, float metallic, float emissive_r, float emissive_g,
    float emissive_b, float rim_strength)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL)
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM material visual handle");

    _clear_payload(visual->owner);
    DvzMaterialDesc material = model == DVZ_MATERIAL_MODEL_STANDARD ? dvz_standard_material_desc()
                               : model == DVZ_MATERIAL_MODEL_PHONG  ? dvz_phong_material_desc()
                                                                    : dvz_material_desc();
    material.model = (DvzMaterialModel)model;
    material.alpha_mode = DVZ_ALPHA_OPAQUE;
    material.opacity = opacity;
    material.base_color_factor[0] = base_r;
    material.base_color_factor[1] = base_g;
    material.base_color_factor[2] = base_b;
    material.base_color_factor[3] = base_a;
    material.phong.ambient = ambient;
    material.phong.diffuse = diffuse;
    material.phong.specular = specular;
    material.phong.shininess = shininess;
    material.standard.roughness = roughness;
    material.standard.specular = standard_specular;
    material.standard.metallic = metallic;
    material.standard.emissive[0] = emissive_r;
    material.standard.emissive[1] = emissive_g;
    material.standard.emissive[2] = emissive_b;
    material.standard.rim_strength = rim_strength;
    if (dvz_visual_set_material(visual->visual, &material) != 0)
        return _fail(visual->owner, "WASM visual material update failed");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_segment_caps(
    uint32_t visual_handle, uint32_t start_cap, uint32_t end_cap)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL)
        return _fail(
            visual != NULL ? visual->owner : NULL, "invalid WASM segment cap visual handle");

    _clear_payload(visual->owner);
    if (dvz_segment_set_caps(visual->visual, (DvzSegmentCap)start_cap, (DvzSegmentCap)end_cap) !=
        0)
    {
        return _fail(visual->owner, "WASM segment cap update failed");
    }
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_path_caps(uint32_t visual_handle, uint32_t start_cap, uint32_t end_cap)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL)
        return _fail(visual != NULL ? visual->owner : NULL, "invalid WASM path cap visual handle");

    _clear_payload(visual->owner);
    if (dvz_path_set_caps(visual->visual, (DvzSegmentCap)start_cap, (DvzSegmentCap)end_cap) != 0)
        return _fail(visual->owner, "WASM path cap update failed");
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_visual_set_path_join(uint32_t visual_handle, uint32_t join, float miter_limit)
{
    DvzWasmApiVisual* visual = _visual(visual_handle);
    if (visual == NULL || visual->owner == NULL || visual->visual == NULL)
        return _fail(
            visual != NULL ? visual->owner : NULL, "invalid WASM path join visual handle");

    _clear_payload(visual->owner);
    if (dvz_path_set_join(visual->visual, (DvzPathJoin)join, miter_limit) != 0)
        return _fail(visual->owner, "WASM path join update failed");
    return 0;
}
