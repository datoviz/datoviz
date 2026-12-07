/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing controller                                                                           */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <float.h>

#include "_assertions.h"
#include "controller_internal.h"
#include "datoviz/controller.h"
#include "datoviz/input.h"
#include "datoviz/math/_cglm.h"
#include "test_controller.h"
#include "testing.h"



/*************************************************************************************************/
/*  Tests                                                                                        */
/**
 * Project authored near/far corners through an asymmetric camera and verify mode transitions.
 *
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
int test_controller_camera_perspective_bounds(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzCamera* camera = dvz_camera_create(NULL);
    ANN(camera);
    float bounds[6] = {-0.7f, 1.3f, -0.4f, 0.9f, 1.0f, 9.0f};
    AT(dvz_camera_set_perspective_bounds(camera, bounds[0], bounds[1], bounds[2], bounds[3],
                                         bounds[4], bounds[5]) == DVZ_OK);
    DvzMVP mvp = {0};
    dvz_camera_mvp(camera, &mvp);
    // These are view-space corners, independent of the camera's look-at view.
    for (uint32_t layer = 0; layer < 2; layer++)
        for (uint32_t side_x = 0; side_x < 2; side_x++)
            for (uint32_t side_y = 0; side_y < 2; side_y++)
            {
                const double distance = bounds[4 + layer];
                double point[4] = {bounds[side_x] * distance / bounds[4],
                                   bounds[2 + side_y] * distance / bounds[4], -distance, 1.0};
                double clip[4] = {0};
                for (uint32_t row = 0; row < 4; row++)
                    for (uint32_t column = 0; column < 4; column++)
                        clip[row] += mvp.proj[column][row] * point[column];
                AT(clip[3] > 0);
                AC(clip[0] / clip[3], side_x ? 1.0 : -1.0, 1e-5);
                AC(clip[1] / clip[3], side_y ? 1.0 : -1.0, 1e-5);
                AC(clip[2] / clip[3], layer ? 1.0 : -1.0, 1e-5);
            }
    float actual[6] = {0};
    AT(dvz_camera_get_perspective_bounds(camera, &actual[0], &actual[1], &actual[2], &actual[3],
                                         &actual[4], &actual[5]) == DVZ_OK);
    for (uint32_t i = 0; i < 6; i++)
        AC(actual[i], bounds[i], 1e-7);
    AT(dvz_camera_get_perspective_bounds(camera, NULL, NULL, NULL, NULL, NULL, NULL) == DVZ_OK);
    AT(dvz_camera_resize(camera, 1600, 300) == DVZ_OK);
    DvzCameraView view = dvz_camera_view();
    view.eye[0] = 2;
    view.eye[1] = 1;
    AT(dvz_camera_set_view(camera, &view) == DVZ_OK);
    DvzMVP changed = {0};
    dvz_camera_mvp(camera, &changed);
    for (uint32_t column = 0; column < 4; column++)
        for (uint32_t row = 0; row < 4; row++)
            AC(changed.proj[column][row], mvp.proj[column][row], 1e-7);

    const float rejected[][6] = {
        {NAN, 1.3f, -.4f, .9f, 1, 9}, {-.7f, INFINITY, -.4f, .9f, 1, 9},
        {2, 1, -.4f, .9f, 1, 9}, {-.7f, 1.3f, 1, 1, 1, 9},
        {-.7f, 1.3f, -.4f, .9f, 0, 9}, {-.7f, 1.3f, -.4f, .9f, -1, 9},
        {-.7f, 1.3f, -.4f, .9f, 1, 1}, {-.7f, 1.3f, -.4f, .9f, 9, 1},
        {-FLT_MAX, FLT_MAX, -.4f, .9f, 1, 9},
        {-1e20f, 1e20f, -1e20f, 1e20f, 1e-20f, 9}};
    for (uint32_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++)
    {
        const float* b = rejected[i];
        AT(dvz_camera_set_perspective_bounds(camera, b[0], b[1], b[2], b[3], b[4], b[5]) ==
           DVZ_ERROR);
        dvz_camera_mvp(camera, &changed);
        for (uint32_t column = 0; column < 4; column++)
            for (uint32_t row = 0; row < 4; row++)
                AC(changed.proj[column][row], mvp.proj[column][row], 1e-7);
    }
    AT(dvz_camera_set_perspective_bounds(NULL, -.7f, 1.3f, -.4f, .9f, 1, 9) == DVZ_ERROR);
    AT(dvz_camera_set_perspective(camera, GLM_PI_4f, .1f, 100) == DVZ_OK);
    actual[0] = 123;
    AT(dvz_camera_get_perspective_bounds(camera, &actual[0], NULL, NULL, NULL, NULL, NULL) ==
       DVZ_ERROR);
    AC(actual[0], 123, 1e-7);
    dvz_camera_mvp(camera, &changed);
    AC(changed.proj[2][0], 0, 1e-7);
    AC(changed.proj[2][1], 0, 1e-7);
    const float wide_x_scale = changed.proj[0][0];
    AT(dvz_camera_resize(camera, 800, 300) == DVZ_OK);
    dvz_camera_mvp(camera, &changed);
    AC(changed.proj[0][0], 2 * wide_x_scale, 1e-6);
    for (uint32_t mode = 0; mode < 2; mode++)
    {
        AT(dvz_camera_set_perspective_bounds(camera, -.7f, 1.3f, -.4f, .9f, 1, 9) == DVZ_OK);
        AT((mode == 0 ? dvz_camera_set_orthographic(camera, 2, .1f, 100) :
                        dvz_camera_set_orthographic_bounds(camera, -2, 2, -1, 1, .1f, 100)) ==
           DVZ_OK);
        AT(dvz_camera_get_perspective_bounds(camera, NULL, NULL, NULL, NULL, NULL, NULL) ==
           DVZ_ERROR);
    }
    dvz_camera_destroy(camera);
    return 0;
}



/*************************************************************************************************/

int test_controller_panzoom_create(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoomDesc desc = dvz_panzoom_desc();
    AT(desc.struct_size == DVZ_STRUCT_SIZE(DvzPanzoomDesc));
    desc.width = 640.0f;
    desc.height = 480.0f;

    DvzPanzoom* panzoom = dvz_panzoom_create(&desc);
    ANN(panzoom);
    AT(panzoom->viewport_size[0] == 640.0f);
    AT(panzoom->viewport_size[1] == 480.0f);
    AT(panzoom->zoom[0] == 1.0f);
    AT(panzoom->zoom[1] == 1.0f);

    dvz_panzoom_destroy(panzoom);
    return 0;
}



int test_controller_panzoom_keep_aspect_drag(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoomDesc desc = dvz_panzoom_desc();
    desc.width = 1600.0f;
    desc.height = 1200.0f;
    desc.controller_flags = DVZ_PANZOOM_FLAGS_KEEP_ASPECT;
    DvzPanzoom* panzoom = dvz_panzoom_create(&desc);
    ANN(panzoom);

    DvzPointerEvent drag = {
        .type = DVZ_POINTER_EVENT_DRAG,
        .button = DVZ_POINTER_BUTTON_RIGHT,
        .pos = {600.0f, 300.0f},
        .content.d.press_pos = {400.0f, 300.0f},
        .content.d.last_pos = {400.0f, 300.0f},
        .content.d.shift = {200.0f, 0.0f},
        .content.d.is_press_valid = true,
    };
    AT(dvz_panzoom_pointer(panzoom, &drag));
    AT(fabsf(panzoom->zoom[0] - panzoom->zoom[1]) < 0.0001f);

    dvz_panzoom_destroy(panzoom);
    return 0;
}



int test_controller_arcball_create(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcballDesc desc = dvz_arcball_desc();
    AT(desc.struct_size == DVZ_STRUCT_SIZE(DvzArcballDesc));
    desc.width = 640.0f;
    desc.height = 480.0f;

    DvzArcball* arcball = dvz_arcball_create(&desc);
    ANN(arcball);
    AT(arcball->viewport_size[0] == 640.0f);
    AT(arcball->viewport_size[1] == 480.0f);
    AT(arcball->zoom == 1.0f);

    dvz_arcball_destroy(arcball);
    return 0;
}



int test_controller_arcball_router_mvp(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    DvzInputResizeEvent resize = {
        .framebuffer_width = 640,
        .framebuffer_height = 480,
        .window_width = 320,
        .window_height = 240,
        .content_scale_x = 2.0f,
        .content_scale_y = 2.0f,
    };
    dvz_input_emit_resize(router, &resize);

    DvzArcball* arcball = dvz_arcball_create(NULL);
    ANN(arcball);
    AT(dvz_arcball_connect(arcball, router) == DVZ_OK);
    AT(arcball->viewport_size[0] == 320.0f);
    AT(arcball->viewport_size[1] == 240.0f);
    AT(dvz_arcball_resize(arcball, 0.0f, 240.0f) == DVZ_ERROR);
    AT(arcball->viewport_size[0] == 320.0f);

    DvzInputEvent drag = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_DRAG,
                .button = DVZ_POINTER_BUTTON_LEFT,
                .pos = {240.0f, 120.0f},
                .content.d.press_pos = {80.0f, 120.0f},
                .content.d.is_press_valid = true,
            },
    };
    dvz_input_emit_event(router, &drag);
    AT(dvz_arcball_is_interacting(arcball));

    DvzCamera* camera = dvz_camera_create(NULL);
    ANN(camera);
    AT(dvz_camera_resize(camera, 640.0f, 480.0f) == DVZ_OK);
    DvzMVP mvp = {0};
    dvz_camera_mvp(camera, &mvp);
    dvz_arcball_mvp(arcball, &mvp);
    AT(fabsf(mvp.model[0][0] - 1.0f) > 0.001f);
    AT(mvp.view[3][2] != 0.0f);
    AT(mvp.proj[0][0] != 0.0f);

    resize.window_width = 800;
    resize.window_height = 600;
    dvz_input_emit_resize(router, &resize);
    AT(arcball->viewport_size[0] == 800.0f);
    AT(arcball->viewport_size[1] == 600.0f);

    AT(dvz_arcball_disconnect(arcball, router) == DVZ_OK);
    AT(arcball->input_router == NULL);
    AT(arcball->input_subscription_id == DVZ_CALLBACK_ID_NONE);
    dvz_camera_destroy(camera);
    dvz_arcball_destroy(arcball);
    dvz_input_router_destroy(router);
    return 0;
}



int test_controller_camera_create(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCameraDesc desc = dvz_camera_desc();
    AT(desc.struct_size == DVZ_STRUCT_SIZE(DvzCameraDesc));
    DvzCamera* camera = dvz_camera_create(&desc);
    ANN(camera);

    DvzMVP mvp = {0};
    AT(dvz_camera_resize(camera, 640.0f, 480.0f) == DVZ_OK);
    AT(dvz_camera_resize(NULL, 640.0f, 480.0f) == DVZ_ERROR);
    dvz_camera_mvp(camera, &mvp);
    AT(mvp.view[3][2] != 0.0f);
    AT(mvp.proj[0][0] != 0.0f);

    dvz_camera_destroy(camera);
    return 0;
}



static int _assert_mat4_close(mat4 actual, mat4 expected, float eps)
{
    for (uint32_t i = 0; i < 4; i++)
    {
        for (uint32_t j = 0; j < 4; j++)
        {
            AC(actual[i][j], expected[i][j], eps);
        }
    }
    return 0;
}



int test_controller_camera_orthographic_bounds(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCamera* camera = dvz_camera_create(NULL);
    ANN(camera);
    AT(dvz_camera_resize(camera, 640.0f, 480.0f) == DVZ_OK);

    DvzMVP mvp = {0};
    mat4 expected = GLM_MAT4_IDENTITY_INIT;

    AT(dvz_camera_set_orthographic_bounds(camera, -2.0f, 4.0f, -1.0f, 3.0f, 0.1f, 100.0f) == 0);
    dvz_camera_mvp(camera, &mvp);
    glm_ortho(-2.0f, 4.0f, -1.0f, 3.0f, 0.1f, 100.0f, expected);
    AT(_assert_mat4_close(mvp.proj, expected, 1e-6f) == 0);

    float left = 0.0f, right = 0.0f, bottom = 0.0f, top = 0.0f, near = 0.0f, far = 0.0f;
    AT(dvz_camera_get_orthographic_bounds(
           camera, &left, &right, &bottom, &top, &near, &far) == 0);
    AC(left, -2.0f, 1e-6f);
    AC(right, 4.0f, 1e-6f);
    AC(bottom, -1.0f, 1e-6f);
    AC(top, 3.0f, 1e-6f);
    AC(near, 0.1f, 1e-6f);
    AC(far, 100.0f, 1e-6f);

    AT(dvz_camera_set_orthographic_bounds(camera, 4.0f, -2.0f, 3.0f, -1.0f, 0.1f, 100.0f) == 0);
    AT(dvz_camera_resize(camera, 1200.0f, 300.0f) == DVZ_OK);
    dvz_camera_mvp(camera, &mvp);
    glm_ortho(4.0f, -2.0f, 3.0f, -1.0f, 0.1f, 100.0f, expected);
    AT(_assert_mat4_close(mvp.proj, expected, 1e-6f) == 0);

    AT(dvz_camera_set_orthographic_bounds(camera, 1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 100.0f) == -1);
    AT(dvz_camera_set_orthographic_bounds(camera, -1.0f, 1.0f, 1.0f, 1.0f, 0.1f, 100.0f) == -1);
    AT(dvz_camera_set_orthographic_bounds(camera, -1.0f, 1.0f, -1.0f, 1.0f, 5.0f, 5.0f) == -1);

    AT(dvz_camera_set_orthographic(camera, 2.0f, 0.1f, 100.0f) == DVZ_OK);
    AT(dvz_camera_get_orthographic_bounds(camera, NULL, NULL, NULL, NULL, NULL, NULL) == -1);
    dvz_camera_mvp(camera, &mvp);
    glm_ortho(-4.0f, 4.0f, -1.0f, 1.0f, 0.1f, 100.0f, expected);
    AT(_assert_mat4_close(mvp.proj, expected, 1e-6f) == 0);

    AT(dvz_camera_set_orthographic_bounds(camera, -2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 100.0f) == 0);
    AT(dvz_camera_set_perspective(camera, GLM_PI_4f, 0.1f, 100.0f) == DVZ_OK);
    AT(dvz_camera_get_orthographic_bounds(camera, NULL, NULL, NULL, NULL, NULL, NULL) == -1);

    dvz_camera_destroy(camera);
    return 0;
}



int test_controller_fly_create(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzFlyDesc desc = dvz_fly_desc();
    AT(desc.struct_size == DVZ_STRUCT_SIZE(DvzFlyDesc));
    DvzFly* fly = dvz_fly_create(&desc);
    ANN(fly);

    vec3 position = {0};
    vec3 target = {0};
    vec3 up = {0};
    dvz_fly_get_position(fly, position);
    dvz_fly_get_target(fly, target);
    dvz_fly_get_up(fly, up);

    AT(position[2] == 3.0f);
    AT(target[2] == 2.0f);
    AT(up[1] == 1.0f);

    dvz_fly_destroy(fly);
    return 0;
}



int test_controller_fly_z_up_lookat_drag(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzFlyDesc desc = dvz_fly_desc();
    desc.mode = DVZ_FLY_MODE_PLANE;
    desc.initial_view.eye[0] = -0.36f;
    desc.initial_view.eye[1] = -3.80f;
    desc.initial_view.eye[2] = +1.34f;
    desc.initial_view.target[0] = 0.00f;
    desc.initial_view.target[1] = 0.00f;
    desc.initial_view.target[2] = 0.22f;
    desc.initial_view.up[0] = 0.0f;
    desc.initial_view.up[1] = 0.0f;
    desc.initial_view.up[2] = 1.0f;

    DvzFly* fly = dvz_fly_create(&desc);
    ANN(fly);

    vec3 position = {0};
    vec3 target = {0};
    dvz_fly_get_position(fly, position);
    dvz_fly_get_target(fly, target);

    vec3 expected = {0}, actual = {0};
    glm_vec3_sub(desc.initial_view.target, desc.initial_view.eye, expected);
    glm_vec3_sub(target, position, actual);
    glm_vec3_normalize(expected);
    glm_vec3_normalize(actual);
    AT(glm_vec3_dot(expected, actual) > 0.999f);

    const float z_before = actual[2];
    DvzPointerEvent drag = {
        .type = DVZ_POINTER_EVENT_DRAG,
        .button = DVZ_POINTER_BUTTON_LEFT,
        .pos = {500.0f, 200.0f},
        .content.d.last_pos = {100.0f, 200.0f},
        .content.d.is_press_valid = true,
    };
    AT(dvz_fly_pointer(fly, &drag));
    dvz_fly_get_position(fly, position);
    dvz_fly_get_target(fly, target);
    glm_vec3_sub(target, position, actual);
    glm_vec3_normalize(actual);
    AT(fabsf(actual[2] - z_before) < 0.0001f);

    dvz_fly_destroy(fly);
    return 0;
}



int test_controller_turntable_create(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzTurntableDesc desc = dvz_turntable_desc();
    AT(desc.struct_size == DVZ_STRUCT_SIZE(DvzTurntableDesc));
    DvzTurntable* turntable = dvz_turntable_create(&desc);
    ANN(turntable);
    AT(turntable->distance > 0.0f);
    AT(turntable->up[1] == 1.0f);

    dvz_turntable_destroy(turntable);
    return 0;
}



int test_controller_desc_abi_rejects_invalid_structs(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoomDesc panzoom = dvz_panzoom_desc();
    panzoom.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panzoom_create(&panzoom) == NULL);
    panzoom = dvz_panzoom_desc();
    panzoom.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panzoom_create(&panzoom) == NULL);

    DvzArcballDesc arcball = dvz_arcball_desc();
    arcball.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&arcball) == NULL);
    arcball = dvz_arcball_desc();
    arcball.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&arcball) == NULL);

    float invalid_zoom_speeds[] = {-1.0f, NAN, INFINITY};
    for (uint32_t i = 0; i < 3; i++)
    {
        arcball = dvz_arcball_desc();
        arcball.zoom_speed = invalid_zoom_speeds[i];
        AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&arcball) == NULL);
    }

    DvzCameraDesc camera = dvz_camera_desc();
    camera.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_camera_create(&camera) == NULL);
    camera = dvz_camera_desc();
    camera.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_camera_create(&camera) == NULL);

    DvzFlyDesc fly = dvz_fly_desc();
    fly.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_fly_create(&fly) == NULL);
    fly = dvz_fly_desc();
    fly.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_fly_create(&fly) == NULL);

    DvzTurntableDesc turntable = dvz_turntable_desc();
    turntable.struct_size = 0;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_turntable_create(&turntable) == NULL);
    turntable = dvz_turntable_desc();
    turntable.flags = 1;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_turntable_create(&turntable) == NULL);

    return 0;
}



/**
 * Apply a routed wheel once regardless of activation count or controller connection order.
 *
 * @param suite Test context.
 * @param item Test case.
 * @return Zero on success.
 */
int test_controller_panzoom_canonical_wheel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t active = 0; active <= 2; active++)
    {
        for (uint32_t connect_first = 0; connect_first < 2; connect_first++)
        {
            DvzInputRouter* router = dvz_input_router();
            DvzPanzoomDesc desc = dvz_panzoom_desc();
            desc.width = 640;
            desc.height = 480;
            DvzPanzoom* actual = dvz_panzoom_create(&desc);
            DvzPanzoom* expected = dvz_panzoom_create(&desc);
            AT(router != NULL && actual != NULL && expected != NULL);
            DvzResult result = DVZ_OK;
            if (connect_first)
            {
                result = dvz_panzoom_connect(actual, router);
                AT(result == DVZ_OK);
            }
            DvzPointerGestureHandler* handles[2] = {0};
            for (uint32_t i = 0; i < active; i++)
            {
                handles[i] = dvz_pointer_gesture_handler(router);
                AT(handles[i] != NULL);
            }
            if (!connect_first)
            {
                result = dvz_panzoom_connect(actual, router);
                AT(result == DVZ_OK);
            }
            // An off-centre anchor also detects repeated changes to pan, not just zoom.
            vec2 direction = {0.5f, -1.5f};
            vec2 anchor = {170, 135};
            result = dvz_panzoom_zoom_wheel(expected, direction, anchor);
            AT(result == DVZ_OK);
            dvz_pointer_emit_wheel(
                router, anchor[0], anchor[1], 640, 480, direction[0], direction[1], 0, 1,
                1000000000, NULL);
            DvzPanzoomState observed = {0}, wanted = {0};
            bool actual_ok = dvz_panzoom_state(actual, &observed);
            bool expected_ok = dvz_panzoom_state(expected, &wanted);
            AT(actual_ok && expected_ok);
            AT(fabsf(wanted.zoom[1] - 1) > 0.001f);
            for (uint32_t axis = 0; axis < 2; axis++)
            {
                AC(observed.pan[axis], wanted.pan[axis], 0.000001f);
                AC(observed.zoom[axis], wanted.zoom[axis], 0.000001f);
            }
            AT(observed.interacting == wanted.interacting);
            result = dvz_panzoom_disconnect(actual, router);
            AT(result == DVZ_OK);
            dvz_panzoom_destroy(actual);
            dvz_panzoom_destroy(expected);
            for (uint32_t i = 0; i < active; i++)
                dvz_pointer_gesture_handler_destroy(handles[i]);
            dvz_input_router_destroy(router);
        }
    }
    return 0;
}



/** Cancellation ends held controller state outside viewports without moving the camera. */
static int test_controller_input_cancel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzPanzoomDesc pd = dvz_panzoom_desc();
    DvzPanzoom* panzoom = dvz_panzoom_create(&pd);
    DvzArcballDesc ad = dvz_arcball_desc();
    DvzArcball* arcball = dvz_arcball_create(&ad);
    DvzFlyDesc fd = dvz_fly_desc();
    DvzFly* fly = dvz_fly_create(&fd);
    DvzTurntableDesc td = dvz_turntable_desc();
    DvzTurntable* turntable = dvz_turntable_create(&td);
    AT(panzoom != NULL && arcball != NULL && fly != NULL && turntable != NULL);
    panzoom->interacting = true;
    arcball->interacting = true;
    fly->interacting = true;
    fly->key_forward = true;
    turntable->interacting = true;
    vec2 pan = {panzoom->pan[0], panzoom->pan[1]};
    vec3 position = {fly->position[0], fly->position[1], fly->position[2]};
    DvzPointerEvent cancel = {.type = DVZ_POINTER_EVENT_CANCEL, .pos = {-999, -999}};
    AT(dvz_panzoom_pointer(panzoom, &cancel));
    AT(dvz_arcball_pointer(arcball, &cancel));
    AT(dvz_fly_pointer(fly, &cancel));
    AT(dvz_turntable_pointer(turntable, &cancel));
    AT(!panzoom->interacting && !arcball->interacting && !fly->interacting &&
       !turntable->interacting && !fly->key_forward);
    AT(panzoom->pan[0] == pan[0] && panzoom->pan[1] == pan[1]);
    AT(fly->position[0] == position[0] && fly->position[1] == position[1] &&
       fly->position[2] == position[2]);
    dvz_panzoom_destroy(panzoom);
    dvz_arcball_destroy(arcball);
    dvz_fly_destroy(fly);
    dvz_turntable_destroy(turntable);
    return 0;
}



/**
 * Register the controller module tests.
 *
 * @param suite test suite
 * @return zero on success
 */
int test_controller(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "controller";
    TST_MODULE(suite, tags);
    TST_CASE(test_controller_input_cancel);
    TST_CASE(test_controller_panzoom_canonical_wheel);
    TST_CASE(test_controller_panzoom_create);
    TST_CASE(test_controller_panzoom_keep_aspect_drag);
    TST_CASE(test_controller_arcball_create);
    TST_CASE(test_controller_arcball_router_mvp);
    TST_CASE(test_controller_camera_create);
    TST_CASE(test_controller_camera_perspective_bounds);
    TST_CASE(test_controller_camera_orthographic_bounds);
    TST_CASE(test_controller_fly_create);
    TST_CASE(test_controller_fly_z_up_lookat_drag);
    TST_CASE(test_controller_turntable_create);
    TST_CASE(test_controller_desc_abi_rejects_invalid_structs);
    return 0;
}
