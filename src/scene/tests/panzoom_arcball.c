/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene panzoom and arcball tests                                                              */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>

#include "_assertions.h"
#include "_controllers.h"
#include "_scene.h"
#include "controller_internal.h"
#include "core/orientation_gizmo_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/scene.h"
#include "datoviz/scene/arcball.h"
#include "datoviz/scene/panzoom.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

typedef struct ControllerDestroyRequestProbe
{
    uint32_t calls;
    DvzFigure* last_figure;
} ControllerDestroyRequestProbe;


static void _controller_destroy_request_frame_callback(DvzFigure* figure, void* user_data)
{
    ControllerDestroyRequestProbe* probe = (ControllerDestroyRequestProbe*)user_data;
    ANN(probe);
    probe->calls++;
    probe->last_figure = figure;
}



/**
 * Project normalized device coordinates onto the test arcball sphere.
 *
 * @param p normalized input position
 * @param out output homogeneous direction
 */
static void _test_screen_to_arcball(vec2 p, vec4 out)
{
    ANN(out);
    float dist = glm_vec2_dot(p, p);
    if (dist <= 1.0f)
    {
        glm_vec4_copy((vec4){p[0], p[1], sqrtf(1.0f - dist), 0.0f}, out);
    }
    else
    {
        glm_vec2_normalize(p);
        glm_vec4_copy((vec4){p[0], p[1], 0.0f, 0.0f}, out);
    }
}



/**
 * Return whether two 4x4 matrices match within an absolute tolerance.
 *
 * @param a first matrix
 * @param b second matrix
 * @param eps absolute tolerance
 * @return whether every coefficient is within tolerance
 */
static bool _test_mat4_close(mat4 a, mat4 b, float eps)
{
    for (uint32_t i = 0; i < 4; i++)
    {
        for (uint32_t j = 0; j < 4; j++)
        {
            if (fabsf(a[i][j] - b[i][j]) > eps)
                return false;
        }
    }
    return true;
}



int test_panzoom_create_reset(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* pz = _dvz_panzoom(800.0f, 600.0f, 0);
    ANN(pz);
    AT(pz->zoom[0] == 1.0f);
    AT(pz->zoom[1] == 1.0f);
    AT(pz->pan[0] == 0.0f);
    AT(pz->pan[1] == 0.0f);

    /* Modify state then reset. */
    AT(dvz_panzoom_pan(pz, (vec2){0.5f, -0.3f}) == DVZ_OK);
    AT(dvz_panzoom_zoom(pz, (vec2){2.0f, 2.0f}) == DVZ_OK);
    AT(dvz_panzoom_reset(pz) == DVZ_OK);
    AT(dvz_panzoom_reset(NULL) == DVZ_ERROR);

    AT(pz->pan[0] == 0.0f);
    AT(pz->pan[1] == 0.0f);
    AT(pz->zoom[0] == 1.0f);
    AT(pz->zoom[1] == 1.0f);

    dvz_panzoom_destroy(pz);
    return 0;
}


int test_panzoom_pan_shift(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* pz = _dvz_panzoom(800.0f, 600.0f, 0);

    /* Shift by half the viewport width → pan[0] should move by 1.0 NDC unit (at zoom=1). */
    AT(dvz_panzoom_pan_shift(pz, (vec2){400.0f, 0.0f}, (vec2){0, 0}) == DVZ_OK);
    /* shift[0] = 2 * 400 / 800 = 1.0; pan[0] = pan_center[0] + 1.0 / zoom[0] = 1.0 */
    AT(fabsf(pz->pan[0] - 1.0f) < 1e-5f);
    AT(fabsf(pz->pan[1]) < 1e-5f);

    dvz_panzoom_destroy(pz);
    return 0;
}


int test_panzoom_setters_update_drag_baseline(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* pz = _dvz_panzoom(800.0f, 400.0f, 0);
    ANN(pz);
    AT(dvz_panzoom_zoom(pz, (vec2){2.0f, 2.0f}) == DVZ_OK);
    AT(dvz_panzoom_pan(pz, (vec2){0.20f, -0.10f}) == DVZ_OK);

    AC(pz->zoom_center[0], pz->zoom[0], 1e-6f);
    AC(pz->zoom_center[1], pz->zoom[1], 1e-6f);
    AC(pz->pan_center[0], pz->pan[0], 1e-6f);
    AC(pz->pan_center[1], pz->pan[1], 1e-6f);

    DvzPointerEvent drag = {
        .type = DVZ_POINTER_EVENT_DRAG,
        .button = DVZ_POINTER_BUTTON_LEFT,
        .content.d.press_pos = {400.0f, 200.0f},
        .content.d.last_pos = {440.0f, 200.0f},
        .content.d.shift = {40.0f, 0.0f},
        .content.d.is_press_valid = true,
        .pos = {440.0f, 200.0f},
    };
    AT(dvz_panzoom_pointer(pz, &drag));
    AC(pz->pan[0], 0.25f, 1e-6f);
    AC(pz->pan[1], -0.10f, 1e-6f);

    dvz_panzoom_destroy(pz);
    return 0;
}


int test_panzoom_zoom_wheel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* pz = _dvz_panzoom(800.0f, 800.0f, 0);

    /* Positive wheel delta should zoom in regardless of platform. */
    AT(dvz_panzoom_zoom_wheel(pz, (vec2){0.0f, 1.0f}, (vec2){400.0f, 400.0f}) == DVZ_OK);
    AT(pz->zoom[0] > 1.0f);
    AT(pz->zoom[1] > 1.0f);

    DvzPanzoom* pz2 = _dvz_panzoom(800.0f, 800.0f, 0);
    AT(dvz_panzoom_zoom_wheel(pz2, (vec2){0.0f, -1.0f}, (vec2){400.0f, 400.0f}) == DVZ_OK);
    AT(pz2->zoom[0] < 1.0f);
    AT(pz2->zoom[1] < 1.0f);

    DvzPanzoom* x_only = _dvz_panzoom(800.0f, 800.0f, DVZ_PANZOOM_FLAGS_FIXED_Y);
    AT(dvz_panzoom_zoom_wheel(x_only, (vec2){0.0f, 1.0f}, (vec2){400.0f, 400.0f}) == DVZ_OK);
    AT(x_only->zoom[0] > 1.0f);
    AC(x_only->zoom[1], 1.0f, 1e-6f);
    AC(x_only->pan[1], 0.0f, 1e-6f);

    dvz_panzoom_destroy(pz);
    dvz_panzoom_destroy(pz2);
    dvz_panzoom_destroy(x_only);
    return 0;
}


int test_panzoom_zoom_limits(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* pz = _dvz_panzoom(800.0f, 800.0f, 0);
    ANN(pz);

    AT(dvz_panzoom_zoom_limits(pz, (vec2){0.5f, 0.25f}, (vec2){4.0f, 8.0f}));
    AT(dvz_panzoom_zoom(pz, (vec2){0.01f, 100.0f}) == DVZ_OK);
    AT(fabsf(pz->zoom[0] - 0.5f) < 1e-6f);
    AT(fabsf(pz->zoom[1] - 8.0f) < 1e-6f);

    AT(dvz_panzoom_zoom(pz, (vec2){1.0f, 1.0f}) == DVZ_OK);
    AT(dvz_panzoom_end(pz) == DVZ_OK);
    AT(
        dvz_panzoom_zoom_shift(pz, (vec2){100000.0f, -100000.0f}, (vec2){400.0f, 400.0f}) ==
        DVZ_OK);
    AT(pz->zoom[0] <= 4.0f);
    AT(pz->zoom[1] >= 0.25f);

    AT(!dvz_panzoom_zoom_limits(pz, (vec2){0.0f, 0.25f}, (vec2){4.0f, 8.0f}));
    AT(!dvz_panzoom_zoom_limits(pz, (vec2){2.0f, 0.25f}, (vec2){1.0f, 8.0f}));

    dvz_panzoom_destroy(pz);
    return 0;
}


int test_panzoom_keep_aspect_right_drag_diagonal_boundary(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* right = _dvz_panzoom(800.0f, 600.0f, DVZ_PANZOOM_FLAGS_KEEP_ASPECT);
    ANN(right);
    DvzPointerEvent ev = {
        .type = DVZ_POINTER_EVENT_DRAG,
        .button = DVZ_POINTER_BUTTON_RIGHT,
        .content.d.press_pos = {400.0f, 300.0f},
        .content.d.is_press_valid = true,
        .pos = {480.0f, 300.0f},
    };
    ev.content.d.shift[0] = ev.pos[0] - ev.content.d.press_pos[0];
    ev.content.d.shift[1] = ev.pos[1] - ev.content.d.press_pos[1];
    AT(dvz_panzoom_pointer(right, &ev));
    AT(right->zoom[0] > 1.0f);
    AT(right->zoom[1] > 1.0f);

    DvzPanzoom* up = _dvz_panzoom(800.0f, 600.0f, DVZ_PANZOOM_FLAGS_KEEP_ASPECT);
    ANN(up);
    ev.pos[0] = 400.0f;
    ev.pos[1] = 220.0f;
    ev.content.d.shift[0] = ev.pos[0] - ev.content.d.press_pos[0];
    ev.content.d.shift[1] = ev.pos[1] - ev.content.d.press_pos[1];
    AT(dvz_panzoom_pointer(up, &ev));
    AT(up->zoom[0] > 1.0f);
    AT(up->zoom[1] > 1.0f);

    DvzPanzoom* out = _dvz_panzoom(800.0f, 600.0f, DVZ_PANZOOM_FLAGS_KEEP_ASPECT);
    ANN(out);
    ev.pos[0] = 320.0f;
    ev.pos[1] = 380.0f;
    ev.content.d.shift[0] = ev.pos[0] - ev.content.d.press_pos[0];
    ev.content.d.shift[1] = ev.pos[1] - ev.content.d.press_pos[1];
    AT(dvz_panzoom_pointer(out, &ev));
    AT(out->zoom[0] < 1.0f);
    AT(out->zoom[1] < 1.0f);

    DvzPanzoom* boundary = _dvz_panzoom(800.0f, 600.0f, DVZ_PANZOOM_FLAGS_KEEP_ASPECT);
    ANN(boundary);
    ev.pos[0] = 480.0f;
    ev.pos[1] = 380.0f;
    ev.content.d.shift[0] = ev.pos[0] - ev.content.d.press_pos[0];
    ev.content.d.shift[1] = ev.pos[1] - ev.content.d.press_pos[1];
    AT(dvz_panzoom_pointer(boundary, &ev));
    AC(boundary->zoom[0], 1.0f, 1e-6f);
    AC(boundary->zoom[1], 1.0f, 1e-6f);

    dvz_panzoom_destroy(right);
    dvz_panzoom_destroy(up);
    dvz_panzoom_destroy(out);
    dvz_panzoom_destroy(boundary);
    return 0;
}


int test_panzoom_viewport_filters_pointer_events(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* left = _dvz_panzoom(400.0f, 400.0f, 0);
    DvzPanzoom* right = _dvz_panzoom(400.0f, 400.0f, 0);
    ANN(left);
    ANN(right);
    dvz_panzoom_viewport(left, 0.0f, 0.0f, 400.0f, 400.0f);
    dvz_panzoom_viewport(right, 400.0f, 0.0f, 400.0f, 400.0f);

    DvzPointerEvent wheel = {
        .type = DVZ_POINTER_EVENT_WHEEL,
        .content.w.dir = {0.0f, 1.0f},
        .pos = {600.0f, 200.0f},
    };
    AT(!dvz_panzoom_pointer(left, &wheel));
    AT(dvz_panzoom_pointer(right, &wheel));
    AT(left->zoom[0] == 1.0f);
    AT(right->zoom[0] > 1.0f);

    DvzPointerEvent drag = {
        .type = DVZ_POINTER_EVENT_DRAG,
        .button = DVZ_POINTER_BUTTON_LEFT,
        .content.d.press_pos = {600.0f, 200.0f},
        .content.d.last_pos = {700.0f, 200.0f},
        .content.d.shift = {100.0f, 0.0f},
        .content.d.is_press_valid = true,
        .pos = {700.0f, 200.0f},
    };
    AT(!dvz_panzoom_pointer(left, &drag));
    AT(dvz_panzoom_pointer(right, &drag));
    AT(fabsf(left->pan[0]) < 1e-5f);
    AT(fabsf(right->pan[0]) > 1e-5f);

    dvz_panzoom_destroy(left);
    dvz_panzoom_destroy(right);
    return 0;
}


int test_panzoom_double_click_resets(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* pz = _dvz_panzoom(800.0f, 600.0f, 0);
    dvz_panzoom_zoom(pz, (vec2){3.0f, 3.0f});
    dvz_panzoom_pan(pz, (vec2){0.5f, 0.5f});

    DvzPointerEvent ev = {.type = DVZ_POINTER_EVENT_DOUBLE_CLICK};
    bool consumed = dvz_panzoom_pointer(pz, &ev);
    AT(consumed);
    AT(pz->zoom[0] == 1.0f);
    AT(pz->pan[0] == 0.0f);

    dvz_panzoom_destroy(pz);
    return 0;
}


int test_panzoom_mvp_identity(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzPanzoom* pz = _dvz_panzoom(800.0f, 600.0f, 0);

    DvzMVP mvp = {0};
    glm_mat4_identity(mvp.model);
    dvz_panzoom_mvp(pz, &mvp);

    /* At identity panzoom the view matrix should place the camera looking down Z. */
    /* view[3][2] (translation z) should be -2 for lookat from (0,0,2) to (0,0,0). */
    AT(fabsf(mvp.view[3][2] - (-2.0f)) < 1e-4f);

    /* At identity panzoom proj maps NDC [-1,1] → [-1,1]. */
    /* For ortho(-1,1,-1,1,-10,10): proj[0][0] = 1, proj[1][1] = 1. */
    AT(fabsf(mvp.proj[0][0] - 1.0f) < 1e-4f);
    AT(fabsf(mvp.proj[1][1] - 1.0f) < 1e-4f);

    dvz_panzoom_destroy(pz);
    return 0;
}


int test_panel_panzoom_getter(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    AT(panel->panzoom == NULL);
    DvzController* controller = dvz_panzoom(scene, NULL);
    ANN(controller);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
    DvzPanzoom* pz = dvz_controller_panzoom(controller);
    ANN(pz);
    AT(pz == panel->panzoom);

    dvz_scene_destroy(scene);
    return 0;
}


int test_shared_panzoom_xy_visible_domains(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(left);
    ANN(right);

    DvzController* controller = dvz_panzoom(scene, NULL);
    ANN(controller);
    DvzPanzoom* panzoom = dvz_controller_panzoom(controller);
    ANN(panzoom);
    AT(dvz_panel_bind_controller(left, controller, DVZ_DIM_MASK_XY) == 0);
    AT(dvz_panel_bind_controller(right, controller, DVZ_DIM_MASK_XY) == 0);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(left, router) == 0);
    AT(dvz_panel_connect_input(right, router) == 0);

    DvzInputEvent ev = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_WHEEL,
                .content.w.dir = {0.0f, 1.0f},
                .pos = {200.0f, 200.0f},
            },
    };
    dvz_input_emit_event(router, &ev);
    AT(panzoom->zoom[0] > 1.0f);

    double left_x0 = 0.0, left_x1 = 0.0, right_x0 = 0.0, right_x1 = 0.0;
    double left_y0 = 0.0, left_y1 = 0.0, right_y0 = 0.0, right_y1 = 0.0;
    AT(dvz_panel_visible_domain(left, DVZ_DIM_X, &left_x0, &left_x1));
    AT(dvz_panel_visible_domain(right, DVZ_DIM_X, &right_x0, &right_x1));
    AT(dvz_panel_visible_domain(left, DVZ_DIM_Y, &left_y0, &left_y1));
    AT(dvz_panel_visible_domain(right, DVZ_DIM_Y, &right_y0, &right_y1));
    AC(left_x0, right_x0, 1e-6);
    AC(left_x1, right_x1, 1e-6);
    AC(left_y0, right_y0, 1e-6);
    AC(left_y1, right_y1, 1e-6);

    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


int test_figure_window_to_layout_coordinates(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1600, 1200, 0);
    ANN(figure);

    float x = 0.0f;
    float y = 0.0f;
    AT(dvz_figure_window_to_layout(figure, 400.0f, 150.0f, 800.0f, 600.0f, 1.0f, 1.0f, &x, &y));
    AC(x, 800.0f, 1e-6f);
    AC(y, 300.0f, 1e-6f);

    AT(dvz_figure_window_to_layout(figure, 10.0f, 15.0f, 0.0f, 0.0f, 2.0f, 3.0f, &x, &y));
    AC(x, 20.0f, 1e-6f);
    AC(y, 45.0f, 1e-6f);

    AT(!dvz_figure_window_to_layout(NULL, 10.0f, 15.0f, 800.0f, 600.0f, 1.0f, 1.0f, &x, &y));

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure panzoom wheel anchors use framebuffer/figure coordinates after HiDPI scaling.
 *
 * @param suite test suite
 * @param item test case
 * @return 0 on success
 */
int test_panzoom_panel_input_uses_hidpi_figure_coordinates(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzController* controller = dvz_panzoom(scene, NULL);
    ANN(controller);
    DvzPanzoom* panzoom = dvz_controller_panzoom(controller);
    ANN(panzoom);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(panel, router) == 0);

    DvzInputResizeEvent resize = {
        .framebuffer_width = 800,
        .framebuffer_height = 400,
        .window_width = 400,
        .window_height = 200,
        .content_scale_x = 2.0f,
        .content_scale_y = 2.0f,
    };
    dvz_input_emit_resize(router, &resize);

    DvzPanzoom* expected = _dvz_panzoom(800.0f, 400.0f, 0);
    ANN(expected);
    dvz_panzoom_zoom_wheel(expected, (vec2){0.0f, 1.0f}, (vec2){600.0f, 100.0f});

    DvzInputEvent wheel = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_WHEEL,
                .content.w.dir = {0.0f, 1.0f},
                .pos = {300.0f, 50.0f},
                .content_scale = 2.0f,
            },
    };
    dvz_input_emit_event(router, &wheel);

    AC(panzoom->zoom[0], expected->zoom[0], 1e-6f);
    AC(panzoom->zoom[1], expected->zoom[1], 1e-6f);
    AC(panzoom->pan[0], expected->pan[0], 1e-6f);
    AC(panzoom->pan[1], expected->pan[1], 1e-6f);

    dvz_panzoom_destroy(expected);
    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure panzoom panel input normalizes drags against the plot viewport, not outer panel chrome.
 *
 * @param suite test suite
 * @param item test case
 * @return 0 on success
 */
int test_panzoom_panel_input_uses_plot_viewport_with_reserve(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    AT(dvz_panel_set_reserve(
           panel,
           &(DvzPanelReserve){
               .left_px = 80.0f, .right_px = 40.0f, .top_px = 20.0f, .bottom_px = 30.0f}) ==
       DVZ_OK);

    DvzController* controller = dvz_panzoom(scene, NULL);
    ANN(controller);
    DvzPanzoom* panzoom = dvz_controller_panzoom(controller);
    ANN(panzoom);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(panel, router) == 0);

    DvzRect plot = {0};
    AT(dvz_panel_plot_rect_px(panel, &plot));
    DvzPanzoom* expected = _dvz_panzoom(plot.width, plot.height, 0);
    ANN(expected);
    AT(dvz_panzoom_viewport(expected, plot.x, plot.y, plot.width, plot.height) == DVZ_OK);

    DvzInputEvent drag = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_DRAG,
                .button = DVZ_POINTER_BUTTON_LEFT,
                .pos = {240.0f, 120.0f},
                .content.d =
                    {
                        .shift = {68.0f, -35.0f},
                        .press_pos = {172.0f, 155.0f},
                        .last_pos = {172.0f, 155.0f},
                        .is_press_valid = true,
                    },
            },
    };
    AT(dvz_panzoom_pointer(expected, &drag.content.pointer));
    dvz_input_emit_event(router, &drag);

    AC(panzoom->pan[0], expected->pan[0], 1e-6f);
    AC(panzoom->pan[1], expected->pan[1], 1e-6f);
    AC(panzoom->zoom[0], expected->zoom[0], 1e-6f);
    AC(panzoom->zoom[1], expected->zoom[1], 1e-6f);

    dvz_panzoom_destroy(expected);
    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure pointer events carry enough window-size context without a prior resize event.
 *
 * @param suite test suite
 * @param item test case
 * @return 0 on success
 */
int test_panzoom_panel_input_uses_event_window_size_without_resize(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzController* controller = dvz_panzoom(scene, NULL);
    ANN(controller);
    DvzPanzoom* panzoom = dvz_controller_panzoom(controller);
    ANN(panzoom);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(panel, router) == 0);

    DvzPanzoom* expected = _dvz_panzoom(800.0f, 400.0f, 0);
    ANN(expected);
    dvz_panzoom_zoom_wheel(expected, (vec2){0.0f, 1.0f}, (vec2){300.0f, 50.0f});

    DvzInputEvent wheel = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_WHEEL,
                .content.w.dir = {0.0f, 1.0f},
                .pos = {300.0f, 50.0f},
                .window_size = {800.0f, 400.0f},
                .content_scale = 2.0f,
            },
    };
    dvz_input_emit_event(router, &wheel);

    AC(panzoom->zoom[0], expected->zoom[0], 1e-6f);
    AC(panzoom->zoom[1], expected->zoom[1], 1e-6f);
    AC(panzoom->pan[0], expected->pan[0], 1e-6f);
    AC(panzoom->pan[1], expected->pan[1], 1e-6f);

    dvz_panzoom_destroy(expected);
    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


int test_split_panzoom_x_y_bindings(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(left);
    ANN(right);

    DvzController* shared_x = dvz_panzoom(scene, NULL);
    DvzController* left_y = dvz_panzoom(scene, NULL);
    DvzController* right_y = dvz_panzoom(scene, NULL);
    ANN(shared_x);
    ANN(left_y);
    ANN(right_y);

    DvzPanzoom* px = dvz_controller_panzoom(shared_x);
    DvzPanzoom* ly = dvz_controller_panzoom(left_y);
    DvzPanzoom* ry = dvz_controller_panzoom(right_y);
    ANN(px);
    ANN(ly);
    ANN(ry);
    dvz_panzoom_pan(px, (vec2){0.25f, 0.0f});
    dvz_panzoom_zoom(px, (vec2){2.0f, 1.0f});
    dvz_panzoom_pan(ly, (vec2){0.0f, +0.10f});
    dvz_panzoom_zoom(ly, (vec2){1.0f, 3.0f});
    dvz_panzoom_pan(ry, (vec2){0.0f, -0.20f});
    dvz_panzoom_zoom(ry, (vec2){1.0f, 4.0f});

    AT(dvz_panel_bind_controller(left, shared_x, DVZ_DIM_MASK_X) == 0);
    AT(dvz_panel_bind_controller(left, left_y, DVZ_DIM_MASK_Y) == 0);
    AT(dvz_panel_bind_controller(right, shared_x, DVZ_DIM_MASK_X) == 0);
    AT(dvz_panel_bind_controller(right, right_y, DVZ_DIM_MASK_Y) == 0);

    double left_x0 = 0.0, left_x1 = 0.0, right_x0 = 0.0, right_x1 = 0.0;
    double left_y0 = 0.0, left_y1 = 0.0, right_y0 = 0.0, right_y1 = 0.0;
    AT(dvz_panel_visible_domain(left, DVZ_DIM_X, &left_x0, &left_x1));
    AT(dvz_panel_visible_domain(right, DVZ_DIM_X, &right_x0, &right_x1));
    AT(dvz_panel_visible_domain(left, DVZ_DIM_Y, &left_y0, &left_y1));
    AT(dvz_panel_visible_domain(right, DVZ_DIM_Y, &right_y0, &right_y1));
    AC(left_x0, right_x0, 1e-6);
    AC(left_x1, right_x1, 1e-6);
    AT(fabs(left_y0 - right_y0) > 1e-3);
    AT(fabs(left_y1 - right_y1) > 1e-3);

    DvzController* replacement_x = dvz_panzoom(scene, NULL);
    ANN(replacement_x);
    AT(dvz_panel_bind_controller(left, replacement_x, DVZ_DIM_MASK_X) == 0);
    AT(dvz_panel_controller(left, DVZ_DIM_X) == replacement_x);
    AT(dvz_panel_controller(left, DVZ_DIM_Y) == left_y);

    dvz_scene_destroy(scene);
    return 0;
}


int test_arcball_scene_binding_uses_panel_input(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    ANN(panel);

    DvzController* controller = dvz_arcball(scene, NULL);
    ANN(controller);
    DvzArcball* arcball = dvz_controller_arcball(controller);
    ANN(arcball);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == 0);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(panel, router) == 0);

    DvzInputEvent outside = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_WHEEL,
                .content.w.dir = {0.0f, 1.0f},
                .pos = {600.0f, 200.0f},
            },
    };
    dvz_input_emit_event(router, &outside);
    AC(arcball->zoom, 1.0f, 1e-6f);

    DvzInputEvent inside = outside;
    inside.content.pointer.pos[0] = 200.0f;
    dvz_input_emit_event(router, &inside);
    AT(arcball->zoom > 1.0f);

    dvz_panel_destroy(panel);
    AT(dvz_controller_arcball(controller) == arcball);

    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


int test_arcball_panel_input_uses_hidpi_figure_coordinates(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(left);
    ANN(right);

    DvzController* left_controller = dvz_arcball(scene, NULL);
    DvzController* right_controller = dvz_arcball(scene, NULL);
    ANN(left_controller);
    ANN(right_controller);
    DvzArcball* left_arcball = dvz_controller_arcball(left_controller);
    DvzArcball* right_arcball = dvz_controller_arcball(right_controller);
    ANN(left_arcball);
    ANN(right_arcball);
    AT(dvz_panel_bind_controller(left, left_controller, DVZ_DIM_MASK_XYZ) == 0);
    AT(dvz_panel_bind_controller(right, right_controller, DVZ_DIM_MASK_XYZ) == 0);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(left, router) == 0);
    AT(dvz_panel_connect_input(right, router) == 0);

    DvzInputResizeEvent resize = {
        .framebuffer_width = 800,
        .framebuffer_height = 400,
        .window_width = 400,
        .window_height = 200,
        .content_scale_x = 2.0f,
        .content_scale_y = 2.0f,
    };
    dvz_input_emit_resize(router, &resize);

    DvzInputEvent wheel = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_WHEEL,
                .content.w.dir = {0.0f, 1.0f},
                .pos = {250.0f, 100.0f},
                .content_scale = 2.0f,
            },
    };
    dvz_input_emit_event(router, &wheel);
    AC(left_arcball->zoom, 1.0f, 1e-6f);
    AT(right_arcball->zoom > 1.0f);

    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


int test_arcball_linked_panel_wheel_targets_each_panel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 900, 300, 0);
    ANN(figure);

    DvzPanel* panels[3] = {
        dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f / 3.0f, 1.0f}),
        dvz_panel(figure, &(DvzPanelDesc){1.0f / 3.0f, 0.0f, 1.0f / 3.0f, 1.0f}),
        dvz_panel(figure, &(DvzPanelDesc){2.0f / 3.0f, 0.0f, 1.0f / 3.0f, 1.0f}),
    };
    DvzController* controllers[3] = {0};
    DvzArcball* arcballs[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
    {
        ANN(panels[i]);
        controllers[i] = dvz_arcball(scene, NULL);
        ANN(controllers[i]);
        arcballs[i] = dvz_controller_arcball(controllers[i]);
        ANN(arcballs[i]);
        AT(dvz_panel_bind_controller(panels[i], controllers[i], DVZ_DIM_MASK_XYZ) == 0);
    }
    for (uint32_t i = 1; i < 3; i++)
    {
        DvzControllerLink* link = dvz_controller_link(
            scene, controllers[0], controllers[i],
            DVZ_CONTROLLER_LINK_ROTATION | DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM,
            DVZ_CONTROLLER_LINK_TWO_WAY);
        ANN(link);
    }

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    for (uint32_t i = 0; i < 3; i++)
        AT(dvz_panel_connect_input(panels[i], router) == 0);

    DvzInputEvent wheel = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_WHEEL,
                .content.w.dir = {0.0f, 1.0f},
                .pos = {450.0f, 150.0f},
            },
    };
    dvz_input_emit_event(router, &wheel);
    AT(arcballs[0]->zoom > 1.0f);
    AC(arcballs[1]->zoom, arcballs[0]->zoom, 1e-6f);
    AC(arcballs[2]->zoom, arcballs[0]->zoom, 1e-6f);

    for (uint32_t i = 0; i < 3; i++)
        AT(dvz_arcball_reset(arcballs[i]) == DVZ_OK);

    wheel.content.pointer.pos[0] = 750.0f;
    dvz_input_emit_event(router, &wheel);
    AT(arcballs[0]->zoom > 1.0f);
    AC(arcballs[1]->zoom, arcballs[0]->zoom, 1e-6f);
    AC(arcballs[2]->zoom, arcballs[0]->zoom, 1e-6f);

    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure a rotation-only arcball link follows drag and release without copying pan or zoom.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_arcball_rotation_only_keeps_target_centered(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* main_panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.75f, 1.0f});
    DvzPanel* gizmo_panel = dvz_panel(figure, &(DvzPanelDesc){0.75f, 0.0f, 0.25f, 0.25f});
    ANN(main_panel);
    ANN(gizmo_panel);

    DvzCameraDesc main_camera_desc = dvz_camera_desc();
    main_camera_desc.view.eye[0] = 1.8f;
    main_camera_desc.view.eye[1] = -2.2f;
    main_camera_desc.view.eye[2] = 1.5f;
    main_camera_desc.view.target[0] = 0.0f;
    main_camera_desc.view.target[1] = 0.0f;
    main_camera_desc.view.target[2] = 0.0f;
    main_camera_desc.view.up[0] = 0.0f;
    main_camera_desc.view.up[1] = 0.0f;
    main_camera_desc.view.up[2] = 1.0f;
    AT(dvz_panel_set_camera_desc(main_panel, &main_camera_desc) == 0);
    DvzCamera* main_camera = dvz_panel_camera(main_panel);
    ANN(main_camera);

    DvzCameraDesc gizmo_camera_desc = dvz_camera_desc();
    gizmo_camera_desc.view.eye[0] = 0.0f;
    gizmo_camera_desc.view.eye[1] = 0.0f;
    gizmo_camera_desc.view.eye[2] = 3.0f;
    gizmo_camera_desc.view.target[0] = 0.0f;
    gizmo_camera_desc.view.target[1] = 0.0f;
    gizmo_camera_desc.view.target[2] = 0.0f;
    gizmo_camera_desc.view.up[0] = 0.0f;
    gizmo_camera_desc.view.up[1] = 1.0f;
    gizmo_camera_desc.view.up[2] = 0.0f;
    AT(dvz_panel_set_camera_desc(gizmo_panel, &gizmo_camera_desc) == 0);
    DvzCamera* gizmo_camera = dvz_panel_camera(gizmo_panel);
    ANN(gizmo_camera);

    DvzController* main_controller = dvz_arcball(scene, NULL);
    DvzController* gizmo_controller = dvz_arcball(scene, NULL);
    ANN(main_controller);
    ANN(gizmo_controller);
    DvzArcball* main_arcball = dvz_controller_arcball(main_controller);
    DvzArcball* gizmo_arcball = dvz_controller_arcball(gizmo_controller);
    ANN(main_arcball);
    ANN(gizmo_arcball);
    AT(dvz_panel_bind_controller(main_panel, main_controller, DVZ_DIM_MASK_XYZ) == 0);
    AT(dvz_panel_bind_controller(gizmo_panel, gizmo_controller, DVZ_DIM_MASK_XYZ) == 0);

    dvz_arcball_pan(main_arcball, (vec2){0.25f, -0.15f});
    dvz_arcball_zoom(main_arcball, 2.25f);
    DvzControllerLink* link = dvz_controller_link(
        scene, main_controller, gizmo_controller, DVZ_CONTROLLER_LINK_ROTATION,
        DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    AC(gizmo_arcball->pan[0], 0.0f, 1e-6f);
    AC(gizmo_arcball->pan[1], 0.0f, 1e-6f);
    AC(gizmo_arcball->zoom, 1.0f, 1e-6f);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(main_panel, router) == 0);

    DvzInputEvent drag = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_DRAG,
                .button = DVZ_POINTER_BUTTON_LEFT,
                .content.d =
                    {
                        .press_pos = {220.0f, 210.0f},
                        .last_pos = {220.0f, 210.0f},
                        .shift = {160.0f, -40.0f},
                        .is_press_valid = true,
                    },
                .pos = {380.0f, 170.0f},
            },
    };
    dvz_input_emit_event(router, &drag);

    DvzMVP main_mvp = {0};
    DvzMVP gizmo_mvp = {0};
    _scene_panel_apply_mvp(main_panel, &main_mvp);
    _scene_panel_apply_mvp(gizmo_panel, &gizmo_mvp);
    AT(_test_mat4_close(main_mvp.model, gizmo_mvp.model, 1e-5f));
    AT(main_arcball->interacting);
    AT(!gizmo_arcball->interacting);
    AC(gizmo_arcball->pan[0], 0.0f, 1e-6f);
    AC(gizmo_arcball->pan[1], 0.0f, 1e-6f);
    AC(gizmo_arcball->zoom, 1.0f, 1e-6f);

    DvzInputEvent drag_stop = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_DRAG_STOP,
                .button = DVZ_POINTER_BUTTON_LEFT,
                .pos = {380.0f, 170.0f},
            },
    };
    dvz_input_emit_event(router, &drag_stop);

    _scene_panel_apply_mvp(main_panel, &main_mvp);
    _scene_panel_apply_mvp(gizmo_panel, &gizmo_mvp);
    AT(_test_mat4_close(main_mvp.model, gizmo_mvp.model, 1e-5f));
    AC(main_arcball->rotation[0], gizmo_arcball->rotation[0], 1e-6f);
    AC(main_arcball->rotation[1], gizmo_arcball->rotation[1], 1e-6f);
    AC(main_arcball->rotation[2], gizmo_arcball->rotation[2], 1e-6f);
    AC(main_arcball->rotation[3], gizmo_arcball->rotation[3], 1e-6f);
    AC(gizmo_arcball->pan[0], 0.0f, 1e-6f);
    AC(gizmo_arcball->pan[1], 0.0f, 1e-6f);
    AC(gizmo_arcball->zoom, 1.0f, 1e-6f);

    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure all-links propagation does not echo a passive target back into an active arcball.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_arcball_bidirectional_does_not_accumulate_drag(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzController* left = dvz_arcball(scene, NULL);
    DvzController* right = dvz_arcball(scene, NULL);
    ANN(left);
    ANN(right);
    DvzArcball* left_arcball = dvz_controller_arcball(left);
    DvzArcball* right_arcball = dvz_controller_arcball(right);
    ANN(left_arcball);
    ANN(right_arcball);

    DvzControllerLink* link = dvz_controller_link(
        scene, left, right,
        DVZ_CONTROLLER_LINK_ROTATION | DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM,
        DVZ_CONTROLLER_LINK_TWO_WAY);
    ANN(link);

    left_arcball->interacting = true;
    dvz_arcball_rotate(left_arcball, (vec2){0.36f, -0.18f}, (vec2){-0.22f, +0.14f});
    dvz_arcball_pan(left_arcball, (vec2){0.08f, -0.04f});
    dvz_arcball_zoom(left_arcball, 1.35f);

    mat4 left_before = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(left_arcball, left_before);

    _dvz_scene_controller_links_propagate(scene);
    _dvz_scene_controller_links_propagate(scene);

    mat4 left_after = GLM_MAT4_IDENTITY_INIT;
    mat4 right_after = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(left_arcball, left_after);
    dvz_arcball_model(right_arcball, right_after);

    AT(_test_mat4_close(left_before, left_after, 1e-5f));
    AT(_test_mat4_close(left_after, right_after, 1e-5f));
    AT(left_arcball->interacting);
    AT(!right_arcball->interacting);
    AC(left_arcball->zoom, right_arcball->zoom, 1e-6f);
    AC(left_arcball->pan[0], right_arcball->pan[0], 1e-6f);
    AC(left_arcball->pan[1], right_arcball->pan[1], 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}


int test_orientation_gizmo_create_place_resize_and_visibility(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 1000, 800, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzCameraDesc camera_desc = dvz_camera_desc();
    camera_desc.view.eye[0] = 1.8f;
    camera_desc.view.eye[1] = -2.2f;
    camera_desc.view.eye[2] = 1.5f;
    camera_desc.view.target[0] = 0.0f;
    camera_desc.view.target[1] = 0.0f;
    camera_desc.view.target[2] = 0.0f;
    camera_desc.view.up[0] = 0.0f;
    camera_desc.view.up[1] = 0.0f;
    camera_desc.view.up[2] = 1.0f;
    AT(dvz_panel_set_camera_desc(panel, &camera_desc) == 0);
    DvzCamera* camera = dvz_panel_camera(panel);
    ANN(camera);

    DvzController* controller = dvz_arcball(scene, NULL);
    ANN(controller);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == 0);
    DvzArcball* arcball = dvz_controller_arcball(controller);
    ANN(arcball);
    AT(dvz_arcball_set(arcball, (vec3){0.35f, -0.20f, 0.15f}) == DVZ_OK);

    DvzOrientationGizmoDesc desc = dvz_orientation_gizmo_desc();
    desc.placement = dvz_placement_panel_corner(
        DVZ_HORIZONTAL_ANCHOR_RIGHT, DVZ_VERTICAL_ANCHOR_BOTTOM, 150.0f, 150.0f, -16.0f,
        -16.0f);
    DvzOrientationGizmo* gizmo = dvz_orientation_gizmo(panel, &desc);
    ANN(gizmo);
    ANN(gizmo->panel);
    ANN(gizmo->axes_visual);
    ANN(gizmo->rings_visual);
    ANN(gizmo->axes_positions);
    ANN(gizmo->axes_normals);
    ANN(gizmo->axes_colors);
    ANN(gizmo->ring_positions);
    ANN(gizmo->ring_colors);
    ANN(gizmo->ring_widths);
    AT(scene->orientation_gizmo_count == 1);
    bool axes_attached = false;
    bool rings_attached = false;
    for (uint32_t vi = 0; vi < gizmo->panel->visual_count; vi++)
    {
        if (gizmo->panel->visuals[vi].visual == gizmo->axes_visual)
        {
            axes_attached = true;
            AT(gizmo->panel->visuals[vi].controller_mode == DVZ_CONTROLLER_APPLY_VIEW_PROJ);
        }
        if (gizmo->panel->visuals[vi].visual == gizmo->rings_visual)
        {
            rings_attached = true;
            AT(gizmo->panel->visuals[vi].controller_mode == DVZ_CONTROLLER_APPLY_VIEW_PROJ);
        }
    }
    AT(axes_attached);
    AT(rings_attached);
    AC(gizmo->panel->desc.x, 0.834f, 1e-6f);
    AC(gizmo->panel->desc.y, 0.7925f, 1e-6f);
    AC(gizmo->panel->desc.width, 0.15f, 1e-6f);
    AC(gizmo->panel->desc.height, 0.1875f, 1e-6f);

    _scene_prepare_orientation_gizmos(figure);
    DvzMVP source_mvp = {0};
    DvzMVP gizmo_mvp = {0};
    _scene_panel_apply_mvp(panel, &source_mvp);
    _scene_panel_apply_mvp(gizmo->panel, &gizmo_mvp);
    mat4 source_view = GLM_MAT4_IDENTITY_INIT;
    mat4 source_model = GLM_MAT4_IDENTITY_INIT;
    mat4 gizmo_view = GLM_MAT4_IDENTITY_INIT;
    mat4 inv_gizmo_view = GLM_MAT4_IDENTITY_INIT;
    mat4 expected = GLM_MAT4_IDENTITY_INIT;
    mat4 tmp = GLM_MAT4_IDENTITY_INIT;
    for (uint32_t col = 0; col < 3; col++)
    {
        for (uint32_t row = 0; row < 3; row++)
        {
            source_view[col][row] = source_mvp.view[col][row];
            source_model[col][row] = source_mvp.model[col][row];
            gizmo_view[col][row] = gizmo_mvp.view[col][row];
        }
    }
    glm_mat4_inv(gizmo_view, inv_gizmo_view);
    glm_mat4_mul(source_view, source_model, tmp);
    glm_mat4_mul(inv_gizmo_view, tmp, expected);
    mat4 axes_transform = GLM_MAT4_IDENTITY_INIT;
    mat4 rings_transform = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_visual_get_transform(gizmo->axes_visual, axes_transform) == 0);
    AT(dvz_visual_get_transform(gizmo->rings_visual, rings_transform) == 0);
    AT(_test_mat4_close(axes_transform, expected, 1e-5f));
    AT(_test_mat4_close(rings_transform, expected, 1e-5f));

    AT(dvz_arcball_reset(arcball) == DVZ_OK);
    _scene_prepare_orientation_gizmos(figure);
    _scene_panel_apply_mvp(panel, &source_mvp);
    _scene_panel_apply_mvp(gizmo->panel, &gizmo_mvp);
    glm_mat4_identity(source_view);
    glm_mat4_identity(source_model);
    glm_mat4_identity(gizmo_view);
    for (uint32_t col = 0; col < 3; col++)
    {
        for (uint32_t row = 0; row < 3; row++)
        {
            source_view[col][row] = source_mvp.view[col][row];
            source_model[col][row] = source_mvp.model[col][row];
            gizmo_view[col][row] = gizmo_mvp.view[col][row];
        }
    }
    glm_mat4_inv(gizmo_view, inv_gizmo_view);
    glm_mat4_mul(source_view, source_model, tmp);
    glm_mat4_mul(inv_gizmo_view, tmp, expected);
    AT(dvz_visual_get_transform(gizmo->axes_visual, axes_transform) == 0);
    AT(_test_mat4_close(axes_transform, expected, 1e-5f));

    AT(dvz_figure_resize(figure, 1200, 900) == DVZ_OK);
    _scene_prepare_orientation_gizmos(figure);
    AC(gizmo->panel->desc.x, 1034.0f / 1200.0f, 1e-6f);
    AC(gizmo->panel->desc.y, 734.0f / 900.0f, 1e-6f);
    AC(gizmo->panel->desc.width, 150.0f / 1200.0f, 1e-6f);
    AC(gizmo->panel->desc.height, 150.0f / 900.0f, 1e-6f);

    AT(dvz_orientation_gizmo_set_visible(gizmo, false) == DVZ_OK);
    AT(!gizmo->visible);
    AT(!gizmo->axes_visual->visible);
    AT(!gizmo->rings_visual->visible);
    AT(dvz_orientation_gizmo_set_visible(gizmo, true) == DVZ_OK);
    AT(gizmo->visible);
    AT(gizmo->axes_visual->visible);
    AT(gizmo->rings_visual->visible);

    dvz_orientation_gizmo_destroy(gizmo);
    AT(!scene->orientation_gizmos[0].active);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure panzoom extent links can copy only one axis.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_panzoom_extent_x_only(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzController* source = dvz_panzoom(scene, NULL);
    DvzController* target = dvz_panzoom(scene, NULL);
    ANN(source);
    ANN(target);
    DvzPanzoom* source_pz = dvz_controller_panzoom(source);
    DvzPanzoom* target_pz = dvz_controller_panzoom(target);
    ANN(source_pz);
    ANN(target_pz);

    dvz_panzoom_pan(source_pz, (vec2){0.30f, -0.40f});
    dvz_panzoom_zoom(source_pz, (vec2){2.0f, 3.0f});

    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_EXTENT_X, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    AC(target_pz->pan[0], source_pz->pan[0], 1e-6f);
    AC(target_pz->zoom[0], source_pz->zoom[0], 1e-6f);
    AC(target_pz->pan[1], 0.0f, 1e-6f);
    AC(target_pz->zoom[1], 1.0f, 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure panzoom extent links resolve through each panel's equal-aspect base extent.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_panzoom_extent_x_equal_aspect_panels(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 600, 200, 0);
    DvzPanel* source_panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 2.0f / 3.0f, 1.0f});
    DvzPanel* target_panel = dvz_panel(figure, &(DvzPanelDesc){2.0f / 3.0f, 0.0f, 1.0f / 3.0f, 1.0f});
    ANN(source_panel);
    ANN(target_panel);

    DvzPanelView2DDesc view = dvz_panel_view2d_desc();
    view.aspect = DVZ_PANEL_VIEW2D_ASPECT_EQUAL;
    AT(dvz_panel_set_view2d(source_panel, &view) == 0);
    AT(dvz_panel_set_view2d(target_panel, &view) == 0);

    DvzController* source = dvz_panzoom(scene, NULL);
    DvzController* target = dvz_panzoom(scene, NULL);
    ANN(source);
    ANN(target);
    AT(dvz_panel_bind_controller(source_panel, source, DVZ_DIM_MASK_XY) == 0);
    AT(dvz_panel_bind_controller(target_panel, target, DVZ_DIM_MASK_XY) == 0);

    DvzPanzoom* source_pz = dvz_controller_panzoom(source);
    DvzPanzoom* target_pz = dvz_controller_panzoom(target);
    ANN(source_pz);
    ANN(target_pz);
    dvz_panzoom_zoom(source_pz, (vec2){2.0f, 1.0f});

    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_EXTENT_X, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    AC(target_pz->pan[0], 0.0f, 1e-6f);
    AC(target_pz->zoom[0], 1.0f, 1e-6f);
    AC(target_pz->zoom[1], 1.0f, 1e-6f);

    float extent[4] = {0};
    AT(_scene_panel_panzoom_extent(target_panel, extent));
    AC(extent[0], -1.0f, 1e-6f);
    AC(extent[1], +1.0f, 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure all-links propagation does not echo passive panzoom extent state into an active drag.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_panzoom_extent_x_bidirectional_does_not_accumulate_drag(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* top = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 0.5f});
    DvzPanel* bottom = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.5f, 1.0f, 0.5f});
    ANN(top);
    ANN(bottom);

    DvzController* top_x = dvz_panzoom(scene, NULL);
    DvzController* bottom_x = dvz_panzoom(scene, NULL);
    ANN(top_x);
    ANN(bottom_x);
    AT(dvz_panel_bind_controller(top, top_x, DVZ_DIM_MASK_X) == 0);
    AT(dvz_panel_bind_controller(bottom, bottom_x, DVZ_DIM_MASK_X) == 0);

    DvzControllerLink* link = dvz_controller_link(
        scene, top_x, bottom_x, DVZ_CONTROLLER_LINK_EXTENT_X, DVZ_CONTROLLER_LINK_TWO_WAY);
    ANN(link);

    DvzPanzoom* top_pz = dvz_controller_panzoom(top_x);
    DvzPanzoom* bottom_pz = dvz_controller_panzoom(bottom_x);
    ANN(top_pz);
    ANN(bottom_pz);
    top_pz->interacting = true;
    top_pz->pan[0] = 0.24f;
    top_pz->pan_center[0] = 0.0f;
    top_pz->zoom[0] = 1.80f;
    top_pz->zoom_center[0] = 1.0f;

    _dvz_scene_controller_links_propagate(scene);
    _dvz_scene_controller_links_propagate(scene);

    AC(top_pz->pan[0], 0.24f, 1e-6f);
    AC(top_pz->pan_center[0], 0.0f, 1e-6f);
    AC(top_pz->zoom[0], 1.80f, 1e-6f);
    AC(top_pz->zoom_center[0], 1.0f, 1e-6f);
    AC(bottom_pz->pan[0], top_pz->pan[0], 1e-6f);
    AC(bottom_pz->zoom[0], top_pz->zoom[0], 1e-6f);
    AC(bottom_pz->pan_center[0], top_pz->pan[0], 1e-6f);
    AC(bottom_pz->zoom_center[0], top_pz->zoom[0], 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure a two-way panzoom link can propagate from the nominal target while it is active.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_panzoom_two_way_target_drives_source(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzController* source = dvz_panzoom(scene, NULL);
    DvzController* target = dvz_panzoom(scene, NULL);
    ANN(source);
    ANN(target);

    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM,
        DVZ_CONTROLLER_LINK_TWO_WAY);
    ANN(link);

    DvzPanzoom* source_pz = dvz_controller_panzoom(source);
    DvzPanzoom* target_pz = dvz_controller_panzoom(target);
    ANN(source_pz);
    ANN(target_pz);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_bind_controller(panel, source, DVZ_DIM_MASK_XY) == 0);
    const uint64_t initial = figure->frame_revision;
    target_pz->interacting = true;
    dvz_panzoom_pan(target_pz, (vec2){-0.25f, +0.15f});
    dvz_panzoom_zoom(target_pz, (vec2){1.6f, 2.2f});

    _dvz_scene_controller_links_propagate(scene);
    AT(figure->frame_revision > initial);
    const uint64_t settled = figure->frame_revision;
    const uint64_t query = figure->query_input_revision;
    _dvz_scene_controller_links_propagate(scene);
    AT(figure->frame_revision == settled);
    AT(figure->query_input_revision == query);


    AC(source_pz->pan[0], target_pz->pan[0], 1e-6f);
    AC(source_pz->pan[1], target_pz->pan[1], 1e-6f);
    AC(source_pz->zoom[0], target_pz->zoom[0], 1e-6f);
    AC(source_pz->zoom[1], target_pz->zoom[1], 1e-6f);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure pointer gestures on the nominal target of a split X/Y link drive the linked X extent.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_panzoom_target_pointer_drives_linked_x_only(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* top = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 0.5f});
    DvzPanel* bottom = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.5f, 1.0f, 0.5f});
    ANN(top);
    ANN(bottom);

    DvzController* top_x = dvz_panzoom(scene, NULL);
    DvzController* bottom_x = dvz_panzoom(scene, NULL);
    DvzController* bottom_y = dvz_panzoom(scene, NULL);
    ANN(top_x);
    ANN(bottom_x);
    ANN(bottom_y);
    DvzPanzoom* top_x_pz = dvz_controller_panzoom(top_x);
    DvzPanzoom* bottom_x_pz = dvz_controller_panzoom(bottom_x);
    DvzPanzoom* bottom_y_pz = dvz_controller_panzoom(bottom_y);
    ANN(top_x_pz);
    ANN(bottom_x_pz);
    ANN(bottom_y_pz);
    AT(dvz_panzoom_zoom_limits(bottom_y_pz, (vec2){1.0f, 1.0f}, (vec2){1.0f, 1.0f}));

    AT(dvz_panel_bind_controller(top, top_x, DVZ_DIM_MASK_X) == 0);
    AT(dvz_panel_bind_controller(bottom, bottom_x, DVZ_DIM_MASK_X) == 0);
    AT(dvz_panel_bind_controller(bottom, bottom_y, DVZ_DIM_MASK_Y) == 0);

    DvzControllerLink* link = dvz_controller_link(
        scene, top_x, bottom_x, DVZ_CONTROLLER_LINK_EXTENT_X, DVZ_CONTROLLER_LINK_TWO_WAY);
    ANN(link);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(top, router) == 0);
    AT(dvz_panel_connect_input(bottom, router) == 0);

    DvzInputResizeEvent resize = {
        .framebuffer_width = 800,
        .framebuffer_height = 400,
        .window_width = 800,
        .window_height = 400,
        .content_scale_x = 1.0f,
        .content_scale_y = 1.0f,
    };
    dvz_input_emit_resize(router, &resize);

    DvzInputEvent wheel = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_WHEEL,
                .content.w.dir = {0.0f, 1.0f},
                .pos = {400.0f, 300.0f},
                .window_size = {800.0f, 400.0f},
                .content_scale = 1.0f,
            },
    };
    dvz_input_emit_event(router, &wheel);

    AT(bottom_x_pz->zoom[0] > 1.0f);
    AC(top_x_pz->zoom[0], bottom_x_pz->zoom[0], 1e-6f);
    AC(top_x_pz->pan[0], bottom_x_pz->pan[0], 1e-6f);
    AC(bottom_y_pz->zoom[1], 1.0f, 1e-6f);
    AC(bottom_y_pz->pan[1], 0.0f, 1e-6f);
    AT(!bottom_x_pz->interacting);

    DvzInputEvent reset = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_DOUBLE_CLICK,
                .pos = {400.0f, 300.0f},
                .window_size = {800.0f, 400.0f},
                .content_scale = 1.0f,
            },
    };
    dvz_input_emit_event(router, &reset);

    AC(bottom_x_pz->zoom[0], 1.0f, 1e-6f);
    AC(bottom_x_pz->pan[0], 0.0f, 1e-6f);
    AC(top_x_pz->zoom[0], 1.0f, 1e-6f);
    AC(top_x_pz->pan[0], 0.0f, 1e-6f);
    AC(bottom_y_pz->zoom[1], 1.0f, 1e-6f);
    AC(bottom_y_pz->pan[1], 0.0f, 1e-6f);
    AT(!bottom_x_pz->interacting);

    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure invalid controller link combinations are rejected.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_validation(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    DvzScene* other = dvz_scene();
    ANN(scene);
    ANN(other);
    DvzController* arc_a = dvz_arcball(scene, NULL);
    DvzController* arc_b = dvz_arcball(scene, NULL);
    DvzController* panzoom = dvz_panzoom(scene, NULL);
    DvzController* other_arc = dvz_arcball(other, NULL);
    ANN(arc_a);
    ANN(arc_b);
    ANN(panzoom);
    ANN(other_arc);

    AT(dvz_controller_link(
           NULL, arc_a, arc_b, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY) ==
       NULL);
    AT(dvz_controller_link(
           scene, NULL, arc_b, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY) ==
       NULL);
    AT(dvz_controller_link(
           scene, arc_a, NULL, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY) ==
       NULL);
    AT(dvz_controller_link(
           scene, arc_a, arc_a, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY) ==
       NULL);
    AT(dvz_controller_link(
           scene, arc_a, arc_b, DVZ_CONTROLLER_LINK_NONE, DVZ_CONTROLLER_LINK_ONE_WAY) ==
       NULL);
    AT(dvz_controller_link(
           scene, arc_a, panzoom, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY) ==
       NULL);
    AT(dvz_controller_link(
           scene, arc_a, other_arc, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY) ==
       NULL);
    AT(dvz_controller_link(
           scene, arc_a, arc_b, DVZ_CONTROLLER_LINK_CAMERA, DVZ_CONTROLLER_LINK_ONE_WAY) ==
       NULL);
    DvzControllerLink* two_way =
        dvz_controller_link(scene, arc_a, arc_b, DVZ_CONTROLLER_LINK_ROTATION,
                            DVZ_CONTROLLER_LINK_TWO_WAY);
    ANN(two_way);

    dvz_scene_destroy(other);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure destroying a controller link stops future propagation.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_link_destroy_stops_arcball_propagation(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzController* source = dvz_arcball(scene, NULL);
    DvzController* target = dvz_arcball(scene, NULL);
    ANN(source);
    ANN(target);
    DvzArcball* source_arcball = dvz_controller_arcball(source);
    DvzArcball* target_arcball = dvz_controller_arcball(target);
    ANN(source_arcball);
    ANN(target_arcball);

    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(dvz_panel_bind_controller(panel, target, DVZ_DIM_MASK_XYZ) == 0);
    const uint64_t initial = figure->frame_revision;
    dvz_arcball_rotate_axis(source_arcball, 0.35f, (vec3){0.0f, 1.0f, 0.0f});
    _dvz_scene_controller_links_propagate(scene);
    AT(figure->frame_revision > initial);
    const uint64_t settled = figure->frame_revision;
    const uint64_t query = figure->query_input_revision;
    _dvz_scene_controller_links_propagate(scene);
    AT(figure->frame_revision == settled);
    AT(figure->query_input_revision == query);


    mat4 source_model = GLM_MAT4_IDENTITY_INIT;
    mat4 target_model = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(source_arcball, source_model);
    dvz_arcball_model(target_arcball, target_model);
    AT(_test_mat4_close(source_model, target_model, 1e-5f));

    dvz_controller_link_destroy(link);
    mat4 target_before = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(target_arcball, target_before);

    dvz_arcball_rotate_axis(source_arcball, 0.45f, (vec3){1.0f, 0.0f, 0.0f});
    _dvz_scene_controller_links_propagate(scene);
    dvz_arcball_model(source_arcball, source_model);
    dvz_arcball_model(target_arcball, target_model);
    AT(_test_mat4_close(target_before, target_model, 1e-5f));
    AT(!_test_mat4_close(source_model, target_model, 1e-5f));

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure destroying a controller detaches panels, destroys links, and reuses slots.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_destroy_detaches_panels_links_and_reuses_slot(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    dvz_controller_destroy(NULL);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(left);
    ANN(right);

    DvzController* source = dvz_arcball(scene, NULL);
    DvzController* target = dvz_arcball(scene, NULL);
    ANN(source);
    ANN(target);
    DvzArcball* source_arcball = dvz_controller_arcball(source);
    ANN(source_arcball);
    AT(dvz_panel_bind_controller(left, source, DVZ_DIM_MASK_XYZ) == 0);
    AT(dvz_panel_bind_controller(right, source, DVZ_DIM_MASK_XYZ) == 0);

    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    AT(link->active);

    ControllerDestroyRequestProbe probe = {0};
    AT(_scene_add_request_frame_callback(
        scene, _controller_destroy_request_frame_callback, &probe));

    dvz_controller_destroy(source);
    AT(probe.calls == 1);
    AT(probe.last_figure == figure);
    AT(dvz_controller_type(source) == DVZ_CONTROLLER_TYPE_NONE);
    AT(dvz_controller_arcball(source) == NULL);
    AT(!link->active);
    for (uint32_t dim = 0; dim < 3; dim++)
    {
        AT(left->controllers[dim] == NULL);
        AT(right->controllers[dim] == NULL);
    }
    AT(left->arcball == NULL);
    AT(right->arcball == NULL);

    dvz_controller_destroy(source);
    AT(probe.calls == 1);

    DvzController* reused = dvz_arcball(scene, NULL);
    AT(reused == source);
    AT(dvz_controller_type(reused) == DVZ_CONTROLLER_TYPE_ARCBALL);
    DvzControllerLink* reused_link = dvz_controller_link(
        scene, reused, target, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY);
    AT(reused_link == link);

    _scene_remove_request_frame_callback(scene, _controller_destroy_request_frame_callback, &probe);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure destroying one partial panzoom binding leaves other dimensions intact.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_controller_destroy_preserves_other_panel_bindings(
    TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzController* x_controller = dvz_panzoom(scene, NULL);
    DvzController* y_controller = dvz_panzoom(scene, NULL);
    ANN(x_controller);
    ANN(y_controller);
    DvzPanzoom* y_panzoom = dvz_controller_panzoom(y_controller);
    ANN(y_panzoom);
    AT(dvz_panel_bind_controller(panel, x_controller, DVZ_DIM_MASK_X) == 0);
    AT(dvz_panel_bind_controller(panel, y_controller, DVZ_DIM_MASK_Y) == 0);
    AT(panel->controllers[DVZ_DIM_X] == x_controller);
    AT(panel->controllers[DVZ_DIM_Y] == y_controller);
    AT(panel->panzoom == y_panzoom);

    dvz_controller_destroy(x_controller);
    AT(panel->controllers[DVZ_DIM_X] == NULL);
    AT(panel->controllers[DVZ_DIM_Y] == y_controller);
    AT(panel->panzoom == y_panzoom);
    AT(dvz_controller_type(y_controller) == DVZ_CONTROLLER_TYPE_PANZOOM);

    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Ensure panel camera and arcball compose into view/projection and model matrices.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_scene_arcball_only_mvp_composition(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzController* controller = dvz_arcball(scene, NULL);
    ANN(controller);
    DvzArcball* arcball = dvz_controller_arcball(controller);
    ANN(arcball);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == DVZ_OK);
    AT(dvz_arcball_set(arcball, (vec3){0.4f, -0.8f, 1.2f}) == DVZ_OK);

    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);

    /* An arcball-only 3-D panel must not return an identity MVP merely because it has no
       panzoom, 2-D view, or explicit camera. */
    AT(fabsf(mvp.model[0][0] - 1.0f) > 1e-3f);
    AT(fabsf(mvp.model[1][2]) > 1e-3f);

    dvz_scene_destroy(scene);
    return 0;
}



int test_scene_camera_arcball_mvp_composition(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzCameraDesc desc = dvz_camera_desc();
    desc.view.eye[0] = 0.0f;
    desc.view.eye[1] = 0.0f;
    desc.view.eye[2] = 3.0f;
    desc.view.target[0] = 0.0f;
    desc.view.target[1] = 0.0f;
    desc.view.target[2] = 0.0f;
    desc.projection.fov_y = GLM_PI_4f;
    desc.projection.near_clip = 0.1f;
    desc.projection.far_clip = 100.0f;
    AT(dvz_panel_set_camera_desc(panel, &desc) == 0);
    DvzCamera* camera = dvz_panel_camera(panel);
    ANN(camera);
    AT(dvz_panel_camera(panel) == camera);

    DvzController* arcball_controller = dvz_arcball(scene, NULL);
    ANN(arcball_controller);
    DvzArcball* arcball = dvz_controller_arcball(arcball_controller);
    ANN(arcball);
    AT(dvz_panel_bind_controller(panel, arcball_controller, DVZ_DIM_MASK_XYZ) == 0);
    AT(dvz_arcball_initial(arcball, (vec3){0.4f, -0.8f, 1.2f}) == DVZ_OK);

    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);

    AT(fabsf(mvp.view[3][2] - (-3.0f)) < 1e-4f);
    AT(mvp.proj[0][0] > 1.0f);
    AT(mvp.proj[1][1] > mvp.proj[0][0]);
    AT(fabsf(mvp.model[0][0] - 1.0f) > 1e-3f);

    dvz_scene_destroy(scene);
    return 0;
}

int test_arcball_create_reset(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 600.0f, 0);
    ANN(arc);

    /* At construction the accumulated matrix should be identity (init angles all zero). */
    mat4 model = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_arcball_model(arc, model) == DVZ_OK);
    AT(dvz_arcball_model(NULL, model) == DVZ_ERROR);
    mat4 identity = GLM_MAT4_IDENTITY_INIT;
    AT(memcmp(model, identity, sizeof(mat4)) == 0);

    dvz_arcball_destroy(arc);
    return 0;
}


int test_arcball_rotate_produces_nonidentity_model(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 800.0f, 0);

    /* Simulate a drag: current position != press position → rotation quaternion not identity. */
    AT(dvz_arcball_rotate(arc, (vec2){0.5f, 0.0f}, (vec2){0.0f, 0.0f}) == DVZ_OK);

    mat4 model = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_arcball_model(arc, model) == DVZ_OK);
    mat4 identity = GLM_MAT4_IDENTITY_INIT;
    AT(memcmp(model, identity, sizeof(mat4)) != 0);

    dvz_arcball_destroy(arc);
    return 0;
}


int test_arcball_end_commits_rotation(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 800.0f, 0);

    AT(dvz_arcball_rotate(arc, (vec2){0.5f, 0.0f}, (vec2){0.0f, 0.0f}) == DVZ_OK);
    mat4 model_before = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_arcball_model(arc, model_before) == DVZ_OK);

    AT(dvz_arcball_end(arc) == DVZ_OK);

    /* After end(), in-flight rotation is identity; mat has been updated.
       dvz_arcball_model should give the same result as before. */
    mat4 model_after = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_arcball_model(arc, model_after) == DVZ_OK);
    AT(memcmp(model_before, model_after, sizeof(mat4)) == 0);

    /* The in-flight rotation is now identity — another rotate from same positions gives same. */
    versor id = GLM_QUAT_IDENTITY_INIT;
    AT(memcmp(arc->rotation, id, sizeof(versor)) == 0);

    dvz_arcball_destroy(arc);
    return 0;
}


int test_arcball_rotate_axis_is_incremental(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 800.0f, 0);

    AT(dvz_arcball_set(arc, (vec3){0.4f, 0.0f, 0.2f}) == DVZ_OK);
    mat4 model_before = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_arcball_model(arc, model_before) == DVZ_OK);

    AT(dvz_arcball_rotate_axis(arc, 0.25f, (vec3){0.0f, 1.0f, 0.0f}) == DVZ_OK);
    AT(dvz_arcball_rotate_axis(NULL, 0.25f, (vec3){0.0f, 1.0f, 0.0f}) == DVZ_ERROR);

    mat4 model_after = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_arcball_model(arc, model_after) == DVZ_OK);
    AT(memcmp(model_before, model_after, sizeof(mat4)) != 0);

    AT(dvz_arcball_rotate(arc, (vec2){0.35f, 0.15f}, (vec2){-0.15f, -0.10f}) == DVZ_OK);
    AT(dvz_arcball_end(arc) == DVZ_OK);
    mat4 model_dragged = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_arcball_model(arc, model_dragged) == DVZ_OK);

    AT(dvz_arcball_rotate_axis(arc, 0.25f, (vec3){0.0f, 1.0f, 0.0f}) == DVZ_OK);

    mat4 model_resumed = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_arcball_model(arc, model_resumed) == DVZ_OK);
    AT(memcmp(model_dragged, model_resumed, sizeof(mat4)) != 0);

    dvz_arcball_destroy(arc);
    return 0;
}


/**
 * Ensure a camera-backed drag keeps the pressed virtual-sphere point under the cursor.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_arcball_camera_view_preserves_drag_anchor(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 600.0f, 0);
    ANN(arc);

    mat4 view = GLM_MAT4_IDENTITY_INIT;
    glm_lookat(
        (vec3){1.8f, -2.2f, 1.5f}, (vec3){0.0f, 0.0f, 0.0f},
        (vec3){0.0f, 0.0f, 1.0f}, view);
    _dvz_arcball_view(arc, view);

    vec2 press_ndc = {-0.20f, 0.0f};
    vec2 cursor_ndc = {0.25f, 0.0f};
    vec4 press_ball = {0};
    vec4 cursor_ball = {0};
    _test_screen_to_arcball(press_ndc, press_ball);
    _test_screen_to_arcball(cursor_ndc, cursor_ball);

    mat4 inv_view = GLM_MAT4_IDENTITY_INIT;
    glm_mat4_inv(view, inv_view);
    vec4 object_anchor = {0};
    glm_mat4_mulv(inv_view, press_ball, object_anchor);

    DvzPointerEvent drag = {
        .type = DVZ_POINTER_EVENT_DRAG,
        .button = DVZ_POINTER_BUTTON_LEFT,
        .content.d =
            {
                .press_pos = {320.0f, 300.0f},
                .last_pos = {320.0f, 300.0f},
                .shift = {180.0f, 0.0f},
                .is_press_valid = true,
            },
        .pos = {500.0f, 300.0f},
    };
    AT(dvz_arcball_pointer(arc, &drag));

    mat4 model = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(arc, model);

    vec4 moved_anchor = {0};
    vec4 moved_view = {0};
    glm_mat4_mulv(model, object_anchor, moved_anchor);
    glm_mat4_mulv(view, moved_anchor, moved_view);
    AC(moved_view[0], cursor_ball[0], 1e-4f);
    AC(moved_view[1], cursor_ball[1], 1e-4f);
    AC(moved_view[2], cursor_ball[2], 1e-4f);

    dvz_arcball_destroy(arc);
    return 0;
}


/**
 * Check that wheel events update arcball zoom and camera dolly.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_zoom_wheel(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 800.0f, 0);
    ANN(arc);
    AT(fabsf(arc->zoom - 1.0f) < 1e-5f);

    DvzPointerEvent wheel_in = {
        .type = DVZ_POINTER_EVENT_WHEEL,
        .content.w.dir = {0.0f, 1.0f},
        .pos = {400.0f, 400.0f},
    };
    AT(dvz_arcball_pointer(arc, &wheel_in));
    AT(arc->zoom > 1.0f);
    float zoom_in = arc->zoom;
#if defined(__APPLE__)
    AT(zoom_in < 1.03f);
#endif

    DvzPointerEvent wheel_out = {
        .type = DVZ_POINTER_EVENT_WHEEL,
        .content.w.dir = {0.0f, -2.0f},
        .pos = {400.0f, 400.0f},
    };
    AT(dvz_arcball_pointer(arc, &wheel_out));
    AT(arc->zoom < zoom_in);

    dvz_arcball_zoom(arc, 2.5f);
    mat4 model = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(arc, model);
    AT(fabsf(model[0][0] - 1.0f) < 1e-5f);

    DvzMVP mvp = {0};
    glm_mat4_identity(mvp.model);
    glm_mat4_identity(mvp.view);
    glm_mat4_identity(mvp.proj);
    dvz_arcball_mvp(arc, &mvp);
    AT(fabsf(mvp.model[0][0] - 1.0f) < 1e-5f);
    AT(fabsf(mvp.view[3][2] - logf(2.5f)) < 1e-5f);
    AT(fabsf(mvp.proj[0][0] - 1.0f) < 1e-5f);
    AT(fabsf(mvp.proj[1][1] - 1.0f) < 1e-5f);

    DvzPointerEvent reset = {.type = DVZ_POINTER_EVENT_DOUBLE_CLICK};
    AT(dvz_arcball_pointer(arc, &reset));
    AT(fabsf(arc->zoom - 1.0f) < 1e-5f);

    DvzArcballDesc defaults = dvz_arcball_desc();
    AC(defaults.zoom_speed, 2.0f, 1e-6f);
    float speeds[] = {0.0f, 1.0f, 4.0f};
    for (uint32_t i = 0; i < 3; i++)
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.zoom_speed = speeds[i];
        DvzController* controller = dvz_arcball(scene, &desc);
        ANN(controller);
        DvzArcball* custom = dvz_controller_arcball(controller);
        ANN(custom);
        float speed = speeds[i] == 0.0f ? 2.0f : speeds[i];
#if defined(__APPLE__)
        float step = 0.0125f * speed;
#else
        float step = 0.05f * speed;
#endif
        wheel_in.content.w.dir[1] = 0.5f;
        AT(dvz_arcball_pointer(custom, &wheel_in));
        AC(logf(custom->zoom), 0.5f * step, 1e-5f);
        AT(dvz_arcball_pointer(custom, &wheel_in));
        AC(logf(custom->zoom), step, 1e-5f);
        // Opposite input reverses the wheel step; reset preserves configuration.
        wheel_in.content.w.dir[1] = -1.0f;
        AT(dvz_arcball_pointer(custom, &wheel_in));
        AC(custom->zoom, 1.0f, 1e-5f);
        AT(dvz_arcball_reset(custom) == DVZ_OK);
        wheel_in.content.w.dir[1] = 1.0f;
        AT(dvz_arcball_pointer(custom, &wheel_in));
        AC(logf(custom->zoom), step, 1e-5f);
        AT(dvz_arcball_zoom(custom, 2.5f) == DVZ_OK);
        AC(custom->zoom, 2.5f, 1e-6f);
        wheel_in.content.w.dir[1] = 1e8f;
        AT(dvz_arcball_pointer(custom, &wheel_in));
        AC(custom->zoom, 1000.0f, 1e-5f);
        wheel_in.content.w.dir[1] = -1e8f;
        AT(dvz_arcball_pointer(custom, &wheel_in));
        AC(custom->zoom, 0.001f, 1e-6f);
        dvz_scene_destroy(scene);
    }
    dvz_arcball_destroy(arc);
    return 0;
}


/**
 * Check that right-drag pans the arcball camera view.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_pan_right_drag(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 600.0f, 0);
    ANN(arc);

    DvzPointerEvent start = {
        .type = DVZ_POINTER_EVENT_DRAG_START,
        .button = DVZ_POINTER_BUTTON_RIGHT,
        .pos = {400.0f, 300.0f},
    };
    AT(dvz_arcball_pointer(arc, &start));
    AT(dvz_arcball_is_interacting(arc));

    DvzPointerEvent drag = {
        .type = DVZ_POINTER_EVENT_DRAG,
        .button = DVZ_POINTER_BUTTON_RIGHT,
        .content.d.press_pos = {400.0f, 300.0f},
        .content.d.last_pos = {400.0f, 300.0f},
        .content.d.shift = {80.0f, -60.0f},
        .content.d.is_press_valid = true,
        .pos = {480.0f, 240.0f},
    };
    AT(dvz_arcball_pointer(arc, &drag));
    AT(fabsf(arc->pan[0] - 0.2f) < 1e-5f);
    AT(fabsf(arc->pan[1] - 0.2f) < 1e-5f);

    mat4 model = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(arc, model);
    AT(fabsf(model[3][0]) < 1e-5f);
    AT(fabsf(model[3][1]) < 1e-5f);

    DvzMVP mvp = {0};
    glm_mat4_identity(mvp.model);
    glm_mat4_identity(mvp.view);
    glm_mat4_identity(mvp.proj);
    dvz_arcball_mvp(arc, &mvp);
    AT(fabsf(mvp.model[3][0]) < 1e-5f);
    AT(fabsf(mvp.model[3][1]) < 1e-5f);
    AT(fabsf(mvp.view[3][0] - 0.2f) < 1e-5f);
    AT(fabsf(mvp.view[3][1] - 0.2f) < 1e-5f);
    AT(fabsf(mvp.proj[3][0]) < 1e-5f);
    AT(fabsf(mvp.proj[3][1]) < 1e-5f);

    DvzPointerEvent stop = {
        .type = DVZ_POINTER_EVENT_DRAG_STOP,
        .button = DVZ_POINTER_BUTTON_RIGHT,
    };
    AT(dvz_arcball_pointer(arc, &stop));
    AT(!dvz_arcball_is_interacting(arc));
    AT(fabsf(arc->pan_center[0] - arc->pan[0]) < 1e-5f);
    AT(fabsf(arc->pan_center[1] - arc->pan[1]) < 1e-5f);

    DvzPointerEvent reset = {.type = DVZ_POINTER_EVENT_DOUBLE_CLICK};
    AT(dvz_arcball_pointer(arc, &reset));
    AT(fabsf(arc->pan[0]) < 1e-5f);
    AT(fabsf(arc->pan[1]) < 1e-5f);

    dvz_arcball_destroy(arc);
    return 0;
}


/**
 * Keep screen-space panning proportional to drag pixels across camera zooms.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_pan_tracks_pixels_at_camera_depth(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t scenario = 0; scenario < 4; scenario++)
    {
        bool orthographic = scenario >= 2;
        bool wide = (scenario % 2) != 0;
        uint32_t width = wide ? 1200 : 800;
        uint32_t height = wide ? 400 : 600;
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, width, height, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        DvzCameraDesc desc = dvz_camera_desc();
        glm_vec3_copy((vec3){0, 0, 3}, desc.view.eye);
        glm_vec3_zero(desc.view.target);
        desc.projection.type = orthographic ? DVZ_CAMERA_ORTHOGRAPHIC : DVZ_CAMERA_PERSPECTIVE;
        desc.projection.fov_y = wide ? 1.2f : 0.72f;
        desc.projection.ortho_height = 4.0f;
        AT(dvz_panel_set_camera_desc(panel, &desc) == DVZ_OK);
        DvzController* controller = dvz_arcball(scene, NULL);
        DvzArcball* arc = dvz_controller_arcball(controller);
        ANN(arc);
        AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == DVZ_OK);
        DvzInputRouter* router = dvz_input_router();
        ANN(router);
        AT(dvz_panel_connect_input(panel, router) == DVZ_OK);
        const float zooms[] = {1.0f, expf(2.0f), expf(2.8f)};
        for (uint32_t z = 0; z < 3; z++)
        {
            AT(dvz_arcball_reset(arc) == DVZ_OK);
            AT(dvz_arcball_zoom(arc, zooms[z]) == DVZ_OK);
            DvzMVP before = {0};
            // Do not rely on a render initializing the input camera projection.
            dvz_camera_mvp(dvz_panel_camera(panel), &before);
            dvz_arcball_mvp(arc, &before);
            DvzInputEvent event = {.type = DVZ_INPUT_EVENT_POINTER};
            DvzPointerEvent* pointer = &event.content.pointer;
            pointer->type = DVZ_POINTER_EVENT_DRAG_START;
            pointer->button = DVZ_POINTER_BUTTON_RIGHT;
            pointer->pos[0] = width / 2.0f;
            pointer->pos[1] = height / 2.0f;
            pointer->window_size[0] = (float)width;
            pointer->window_size[1] = (float)height;
            pointer->content_scale = 1.0f;
            dvz_input_emit_event(router, &event);
            pointer->type = DVZ_POINTER_EVENT_DRAG;
            glm_vec2_copy(pointer->pos, pointer->content.d.press_pos);
            glm_vec2_copy(pointer->pos, pointer->content.d.last_pos);
            pointer->content.d.shift[0] = 40;
            pointer->content.d.shift[1] = -30;
            pointer->content.d.is_press_valid = true;
            pointer->pos[0] += 40;
            pointer->pos[1] -= 30;
            dvz_input_emit_event(router, &event);
            pointer->type = DVZ_POINTER_EVENT_DRAG_STOP;
            dvz_input_emit_event(router, &event);
            DvzMVP after = {0};
            _scene_panel_apply_mvp(panel, &after);
            vec4 eye_before = {0}, eye_after = {0}, clip_before = {0}, clip_after = {0};
            glm_mat4_mulv(before.view, (vec4){0, 0, 0, 1}, eye_before);
            glm_mat4_mulv(after.view, (vec4){0, 0, 0, 1}, eye_after);
            glm_mat4_mulv(before.proj, eye_before, clip_before);
            glm_mat4_mulv(after.proj, eye_after, clip_after);
            float dx =
                (clip_after[0] / clip_after[3] - clip_before[0] / clip_before[3]) * width / 2;
            float dy =
                (clip_after[1] / clip_after[3] - clip_before[1] / clip_before[3]) * height / 2;
            AT(fabsf(dx - 40) < 1e-3f);
            AT(fabsf(dy - 30) < 1e-3f);
        }
        dvz_scene_destroy(scene);
        dvz_input_router_destroy(router);
    }
    return 0;
}


int test_arcball_interaction_state(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 600.0f, 0);
    ANN(arc);

    AT(!dvz_arcball_is_interacting(NULL));
    AT(!dvz_arcball_is_interacting(arc));

    DvzPointerEvent press = {.type = DVZ_POINTER_EVENT_PRESS, .button = DVZ_POINTER_BUTTON_LEFT};
    AT(dvz_arcball_pointer(arc, &press));
    AT(dvz_arcball_is_interacting(arc));

    DvzPointerEvent release = {
        .type = DVZ_POINTER_EVENT_RELEASE,
        .button = DVZ_POINTER_BUTTON_LEFT,
    };
    AT(dvz_arcball_pointer(arc, &release));
    AT(!dvz_arcball_is_interacting(arc));

    DvzPointerEvent drag_start = {
        .type = DVZ_POINTER_EVENT_DRAG_START,
        .button = DVZ_POINTER_BUTTON_LEFT,
    };
    AT(dvz_arcball_pointer(arc, &drag_start));
    AT(dvz_arcball_is_interacting(arc));

    DvzPointerEvent drag_stop = {
        .type = DVZ_POINTER_EVENT_DRAG_STOP,
        .button = DVZ_POINTER_BUTTON_LEFT,
    };
    AT(dvz_arcball_pointer(arc, &drag_stop));
    AT(!dvz_arcball_is_interacting(arc));

    dvz_arcball_destroy(arc);
    return 0;
}


/*************************************************************************************************/
/*  Camera tests                                                                                 */
int test_arcball_double_click_resets(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzArcball* arc = _dvz_arcball(800.0f, 600.0f, 0);

    /* Apply a rotation then commit it. */
    dvz_arcball_rotate(arc, (vec2){0.5f, 0.3f}, (vec2){-0.2f, -0.1f});
    dvz_arcball_end(arc);

    /* Double-click resets. */
    DvzPointerEvent ev = {.type = DVZ_POINTER_EVENT_DOUBLE_CLICK};
    bool consumed = dvz_arcball_pointer(arc, &ev);
    AT(consumed);

    mat4 model = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(arc, model);
    mat4 identity = GLM_MAT4_IDENTITY_INIT;
    AT(memcmp(model, identity, sizeof(mat4)) == 0);

    dvz_arcball_destroy(arc);
    return 0;
}


/**
 * A centered rotation drag must remain effective after panning the object offscreen.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_rotation_after_large_pan(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600.0f, 0.01f, 100.0f, projection);
    const DvzPointerButton buttons[] = {DVZ_POINTER_BUTTON_RIGHT, DVZ_POINTER_BUTTON_MIDDLE};
    for (uint32_t i = 0; i < 2; i++)
    {
        DvzArcball* original = _dvz_arcball(800, 600, 0);
        DvzArcball* moved = _dvz_arcball(800, 600, 0);
        ANN(original);
        ANN(moved);
        _dvz_arcball_camera(original, view, projection);
        _dvz_arcball_camera(moved, view, projection);
        DvzPointerEvent pan = {
            .type = DVZ_POINTER_EVENT_DRAG_START,
            .button = buttons[i],
            .pos = {400, 300},
        };
        AT(dvz_arcball_pointer(moved, &pan));
        pan.type = DVZ_POINTER_EVENT_DRAG;
        pan.pos[0] = 2000;
        glm_vec2_copy((vec2){400, 300}, pan.content.d.press_pos);
        glm_vec2_copy((vec2){1600, 0}, pan.content.d.shift);
        pan.content.d.is_press_valid = true;
        AT(dvz_arcball_pointer(moved, &pan));
        pan.type = DVZ_POINTER_EVENT_DRAG_STOP;
        AT(dvz_arcball_pointer(moved, &pan));
        DvzMVP before = {0};
        glm_mat4_copy(view, before.view);
        glm_mat4_copy(projection, before.proj);
        dvz_arcball_mvp(moved, &before);
        vec4 eye = {0}, clip = {0};
        glm_mat4_mulv(before.view, (vec4){0, 0, 0, 1}, eye);
        glm_mat4_mulv(before.proj, eye, clip);
        AT(fabsf(clip[0] / clip[3]) > 1.0f);
        DvzPointerEvent rotate = {
            .type = DVZ_POINTER_EVENT_DRAG_START,
            .button = DVZ_POINTER_BUTTON_LEFT,
            .pos = {400, 300},
        };
        AT(dvz_arcball_pointer(original, &rotate));
        AT(dvz_arcball_pointer(moved, &rotate));
        rotate.type = DVZ_POINTER_EVENT_DRAG;
        rotate.pos[0] = 500;
        glm_vec2_copy((vec2){400, 300}, rotate.content.d.press_pos);
        rotate.content.d.is_press_valid = true;
        AT(dvz_arcball_pointer(original, &rotate));
        AT(dvz_arcball_pointer(moved, &rotate));
        mat4 original_model = GLM_MAT4_IDENTITY_INIT;
        mat4 moved_model = GLM_MAT4_IDENTITY_INIT;
        dvz_arcball_model(original, original_model);
        dvz_arcball_model(moved, moved_model);
        AT(fabsf(original_model[0][2]) > 0.1f);
        for (uint32_t col = 0; col < 3; col++)
            for (uint32_t row = 0; row < 3; row++)
                AC(original_model[col][row], moved_model[col][row], 1e-5f);
        dvz_arcball_destroy(original);
        dvz_arcball_destroy(moved);
    }
    return 0;
}



/**
 * Equivalent viewport drags must produce the same orientation regardless of pan.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_rotation_gesture_stays_viewport_centered(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600.0f, 0.01f, 100.0f, projection);
    for (uint32_t zoomed = 0; zoomed < 2; zoomed++)
    {
        DvzArcball* original = _dvz_arcball(800, 600, 0);
        DvzArcball* moved = _dvz_arcball(800, 600, 0);
        ANN(original);
        ANN(moved);
        _dvz_arcball_camera(original, view, projection);
        _dvz_arcball_camera(moved, view, projection);
        AT(dvz_arcball_zoom(original, zoomed ? expf(2.0f) : 1.0f) == DVZ_OK);
        AT(dvz_arcball_zoom(moved, zoomed ? expf(2.0f) : 1.0f) == DVZ_OK);
        AT(dvz_arcball_pan(moved, (vec2){0.2f, -0.1f}) == DVZ_OK);
        DvzPointerEvent drag = {
            .type = DVZ_POINTER_EVENT_DRAG, .button = DVZ_POINTER_BUTTON_LEFT,
            .pos = {500, 300},
            .content.d = {.press_pos = {320, 300}, .is_press_valid = true},
        };
        AT(dvz_arcball_pointer(original, &drag));
        AT(dvz_arcball_pointer(moved, &drag));
        mat4 original_model = GLM_MAT4_IDENTITY_INIT;
        mat4 moved_model = GLM_MAT4_IDENTITY_INIT;
        dvz_arcball_model(original, original_model);
        dvz_arcball_model(moved, moved_model);
        for (uint32_t col = 0; col < 3; col++)
            for (uint32_t row = 0; row < 3; row++)
                AC(original_model[col][row], moved_model[col][row], 1e-5f);
        dvz_arcball_destroy(original);
        dvz_arcball_destroy(moved);
    }
    return 0;
}



/**
 * Compose a controller's effective object-to-eye transform without a renderer.
 *
 * @param arc arcball controller
 * @param view base camera view
 * @param projection base camera projection
 * @param out effective object-to-eye transform
 */
static void _test_arcball_eye_matrix(DvzArcball* arc, mat4 view, mat4 projection, mat4 out)
{
    DvzMVP mvp = {0};
    glm_mat4_copy(view, mvp.view);
    glm_mat4_copy(projection, mvp.proj);
    dvz_arcball_mvp(arc, &mvp);
    glm_mat4_mul(mvp.view, mvp.model, out);
}



/**
 * Orbit the centered inspection target without jumps across pan, zoom, camera and reset changes.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_orbit_preserves_inspection_target(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t scenario = 0; scenario < 4; scenario++)
    {
        mat4 view = GLM_MAT4_IDENTITY_INIT;
        mat4 projection = GLM_MAT4_IDENTITY_INIT;
        if ((scenario % 2) == 0)
            glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
        else
            glm_lookat((vec3){2, -3, 4}, (vec3){0, 0, 0}, (vec3){0, 0, 1}, view);
        if (scenario >= 2)
            glm_ortho(-2, 2, -1.5f, 1.5f, 0.01f, 100, projection);
        else
            glm_perspective(0.72f, 800.0f / 600.0f, 0.01f, 100, projection);
        DvzArcball* arc = _dvz_arcball(800, 600, DVZ_ARCBALL_FLAGS_VIEWPORT_ORBIT);
        ANN(arc);
        _dvz_arcball_camera(arc, view, projection);
        AT(dvz_arcball_initial(arc, (vec3){0.2f, -0.4f, 0.1f}) == DVZ_OK);
        mat4 initial_eye = GLM_MAT4_IDENTITY_INIT;
        _test_arcball_eye_matrix(arc, view, projection, initial_eye);
        vec4 previous_target = {0, 0, 0, 1};
        for (uint32_t cycle = 0; cycle < 3; cycle++)
        {
            AT(dvz_arcball_zoom(arc, expf(0.5f * cycle)) == DVZ_OK);
            DvzPointerEvent pan = {
                .type = DVZ_POINTER_EVENT_DRAG_START,
                .button = cycle == 1 ? DVZ_POINTER_BUTTON_MIDDLE : DVZ_POINTER_BUTTON_RIGHT,
                .pos = {400, 300},
            };
            AT(dvz_arcball_pointer(arc, &pan));
            pan.type = DVZ_POINTER_EVENT_DRAG;
            glm_vec2_copy((vec2){400, 300}, pan.content.d.press_pos);
            glm_vec2_copy((vec2){260 - 70.0f * cycle, -130 + 40.0f * cycle}, pan.content.d.shift);
            glm_vec2_add(pan.content.d.press_pos, pan.content.d.shift, pan.pos);
            pan.content.d.is_press_valid = true;
            AT(dvz_arcball_pointer(arc, &pan));
            pan.type = DVZ_POINTER_EVENT_DRAG_STOP;
            AT(dvz_arcball_pointer(arc, &pan));

            mat4 before = GLM_MAT4_IDENTITY_INIT;
            _test_arcball_eye_matrix(arc, view, projection, before);
            vec4 old_eye = {0};
            glm_mat4_mulv(before, previous_target, old_eye);
            // These symmetric projections put the viewport center on the eye's Z axis.
            mat4 inverse_eye = GLM_MAT4_IDENTITY_INIT;
            glm_mat4_inv(before, inverse_eye);
            vec4 target = {0};
            glm_mat4_mulv(inverse_eye, (vec4){0, 0, old_eye[2], 1}, target);
            glm_vec4_scale(target, 1.0f / target[3], target);
            vec4 target_eye = {0};
            glm_mat4_mulv(before, target, target_eye);

            DvzPointerEvent rotate = {
                .type = DVZ_POINTER_EVENT_DRAG_START,
                .button = DVZ_POINTER_BUTTON_LEFT,
                .pos = {390, 310},
            };
            AT(dvz_arcball_pointer(arc, &rotate));
            mat4 after = GLM_MAT4_IDENTITY_INIT;
            _test_arcball_eye_matrix(arc, view, projection, after);
            AT(_test_mat4_close(before, after, 2e-5f));
            rotate.type = DVZ_POINTER_EVENT_DRAG;
            glm_vec2_copy(rotate.pos, rotate.content.d.press_pos);
            rotate.content.d.is_press_valid = true;
            AT(dvz_arcball_pointer(arc, &rotate));
            _test_arcball_eye_matrix(arc, view, projection, after);
            AT(_test_mat4_close(before, after, 2e-5f));
            for (uint32_t step = 0; step < 2; step++)
            {
                rotate.pos[0] = 470 + 35.0f * step;
                rotate.pos[1] = 260 - 20.0f * step;
                AT(dvz_arcball_pointer(arc, &rotate));
                _test_arcball_eye_matrix(arc, view, projection, after);
                AT(!_test_mat4_close(before, after, 1e-3f));
                vec4 after_target = {0};
                glm_mat4_mulv(after, target, after_target);
                for (uint32_t axis = 0; axis < 4; axis++)
                    AC(target_eye[axis], after_target[axis], 2e-4f);
            }
            mat4 live = GLM_MAT4_IDENTITY_INIT;
            glm_mat4_copy(after, live);
            rotate.type = DVZ_POINTER_EVENT_DRAG_STOP;
            AT(dvz_arcball_pointer(arc, &rotate));
            _test_arcball_eye_matrix(arc, view, projection, after);
            AT(_test_mat4_close(live, after, 2e-5f));
            glm_vec4_copy(target, previous_target);
        }
        AT(dvz_arcball_reset(arc) == DVZ_OK);
        mat4 reset_eye = GLM_MAT4_IDENTITY_INIT;
        _test_arcball_eye_matrix(arc, view, projection, reset_eye);
        AT(_test_mat4_close(initial_eye, reset_eye, 2e-5f));
        dvz_arcball_destroy(arc);
    }
    return 0;
}



/**
 * A live orbit keeps its initial camera basis until its pose is committed.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_orbit_freezes_camera_basis(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 changed_view = GLM_MAT4_IDENTITY_INIT;
    mat4 identity = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_lookat((vec3){3, 2, 4}, (vec3){0, 0, 0}, (vec3){0, 0, 1}, changed_view);
    glm_perspective(0.72f, 800.0f / 600.0f, 0.01f, 100, projection);
    DvzArcball* arc = _dvz_arcball(800, 600, DVZ_ARCBALL_FLAGS_VIEWPORT_ORBIT);
    ANN(arc);
    _dvz_arcball_camera(arc, view, projection);
    AT(dvz_arcball_pan(arc, (vec2){0.8f, -0.5f}) == DVZ_OK);
    DvzPointerEvent rotate = {
        .type = DVZ_POINTER_EVENT_DRAG_START,
        .button = DVZ_POINTER_BUTTON_LEFT,
        .pos = {390, 310},
    };
    AT(dvz_arcball_pointer(arc, &rotate));
    rotate.type = DVZ_POINTER_EVENT_DRAG;
    glm_vec2_copy(rotate.pos, rotate.content.d.press_pos);
    glm_vec2_copy((vec2){510, 250}, rotate.pos);
    rotate.content.d.is_press_valid = true;
    AT(dvz_arcball_pointer(arc, &rotate));
    mat4 before = GLM_MAT4_IDENTITY_INIT;
    // An identity supplied view exposes the same world pose across camera updates.
    _test_arcball_eye_matrix(arc, identity, projection, before);
    _dvz_arcball_camera(arc, changed_view, projection);
    mat4 after = GLM_MAT4_IDENTITY_INIT;
    _test_arcball_eye_matrix(arc, identity, projection, after);
    AT(_test_mat4_close(before, after, 2e-5f));
    AT(dvz_arcball_pointer(arc, &rotate));
    _test_arcball_eye_matrix(arc, identity, projection, after);
    AT(_test_mat4_close(before, after, 2e-5f));
    _dvz_arcball_clear_view(arc);
    _test_arcball_eye_matrix(arc, identity, projection, after);
    AT(_test_mat4_close(before, after, 2e-5f));
    AT(dvz_arcball_pointer(arc, &rotate));
    _test_arcball_eye_matrix(arc, identity, projection, after);
    AT(_test_mat4_close(before, after, 2e-5f));
    rotate.type = DVZ_POINTER_EVENT_DRAG_STOP;
    AT(dvz_arcball_pointer(arc, &rotate));
    _test_arcball_eye_matrix(arc, identity, projection, after);
    AT(_test_mat4_close(before, after, 2e-5f));
    dvz_arcball_destroy(arc);
    return 0;
}



/**
 * Full links copy the live inspection pose while rotation links keep their target centered.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_controller_link_arcball_live_orbit_pose(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600.0f, 0.01f, 100, projection);
    for (uint32_t full = 0; full < 2; full++)
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_VIEWPORT_ORBIT;
        DvzController* source = dvz_arcball(scene, &desc);
        DvzController* target = dvz_arcball(scene, &desc);
        ANN(source);
        ANN(target);
        DvzArcball* source_arc = dvz_controller_arcball(source);
        DvzArcball* target_arc = dvz_controller_arcball(target);
        ANN(source_arc);
        ANN(target_arc);
        _dvz_arcball_camera(source_arc, view, projection);
        _dvz_arcball_camera(target_arc, view, projection);
        AT(dvz_arcball_pan(source_arc, (vec2){0.8f, -0.5f}) == DVZ_OK);
        AT(dvz_arcball_zoom(source_arc, 1.5f) == DVZ_OK);
        uint32_t flags = DVZ_CONTROLLER_LINK_ROTATION;
        if (full)
            flags |= DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM;
        DvzControllerLink* link =
            dvz_controller_link(scene, source, target, flags, DVZ_CONTROLLER_LINK_ONE_WAY);
        ANN(link);
        DvzPointerEvent rotate = {
            .type = DVZ_POINTER_EVENT_DRAG_START,
            .button = DVZ_POINTER_BUTTON_LEFT,
            .pos = {390, 310},
        };
        AT(dvz_arcball_pointer(source_arc, &rotate));
        rotate.type = DVZ_POINTER_EVENT_DRAG;
        glm_vec2_copy(rotate.pos, rotate.content.d.press_pos);
        glm_vec2_copy((vec2){510, 250}, rotate.pos);
        rotate.content.d.is_press_valid = true;
        AT(dvz_arcball_pointer(source_arc, &rotate));
        for (uint32_t committed = 0; committed < 2; committed++)
        {
            if (committed)
            {
                rotate.type = DVZ_POINTER_EVENT_DRAG_STOP;
                AT(dvz_arcball_pointer(source_arc, &rotate));
            }
            _dvz_scene_controller_links_propagate(scene);
            mat4 source_model = GLM_MAT4_IDENTITY_INIT;
            mat4 target_model = GLM_MAT4_IDENTITY_INIT;
            dvz_arcball_model(source_arc, source_model);
            dvz_arcball_model(target_arc, target_model);
            AT(_test_mat4_close(source_model, target_model, 2e-5f));
            mat4 source_eye = GLM_MAT4_IDENTITY_INIT;
            mat4 target_eye = GLM_MAT4_IDENTITY_INIT;
            _test_arcball_eye_matrix(source_arc, view, projection, source_eye);
            _test_arcball_eye_matrix(target_arc, view, projection, target_eye);
            if (full)
            {
                AT(_test_mat4_close(source_eye, target_eye, 2e-5f));
            }
            else
            {
                vec4 target_origin = {0};
                glm_mat4_mulv(target_eye, (vec4){0, 0, 0, 1}, target_origin);
                AC(target_origin[0], 0, 2e-5f);
                AC(target_origin[1], 0, 2e-5f);
                AC(target_origin[2], -3, 2e-5f);
            }
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * A pan-only link preserves a live target's frozen basis and cumulative drag anchor.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_controller_link_arcball_pan_keeps_active_rotation(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_VIEWPORT_ORBIT;
    DvzController* source = dvz_arcball(scene, &desc);
    DvzController* target = dvz_arcball(scene, &desc);
    ANN(source);
    ANN(target);
    DvzArcball* source_arc = dvz_controller_arcball(source);
    DvzArcball* target_arc = dvz_controller_arcball(target);
    ANN(source_arc);
    ANN(target_arc);
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 changed_view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_lookat((vec3){3, 2, 4}, (vec3){0, 0, 0}, (vec3){0, 0, 1}, changed_view);
    glm_perspective(0.72f, 800.0f / 600.0f, 0.01f, 100, projection);
    DvzArcball* control_arc = _dvz_arcball(800, 600, DVZ_ARCBALL_FLAGS_VIEWPORT_ORBIT);
    ANN(control_arc);
    _dvz_arcball_camera(control_arc, view, projection);
    AT(dvz_arcball_pan(control_arc, (vec2){0.8f, -0.5f}) == DVZ_OK);
    _dvz_arcball_camera(source_arc, view, projection);
    _dvz_arcball_camera(target_arc, view, projection);
    AT(dvz_arcball_pan(source_arc, (vec2){0.8f, -0.5f}) == DVZ_OK);
    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_PAN, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    DvzPointerEvent rotate = {
        .type = DVZ_POINTER_EVENT_DRAG_START,
        .button = DVZ_POINTER_BUTTON_LEFT,
        .pos = {390, 310},
    };
    AT(dvz_arcball_pointer(target_arc, &rotate));
    AT(dvz_arcball_pointer(control_arc, &rotate));
    rotate.type = DVZ_POINTER_EVENT_DRAG;
    glm_vec2_copy(rotate.pos, rotate.content.d.press_pos);
    glm_vec2_copy((vec2){510, 250}, rotate.pos);
    rotate.content.d.is_press_valid = true;
    AT(dvz_arcball_pointer(target_arc, &rotate));
    AT(dvz_arcball_pointer(control_arc, &rotate));
    _dvz_arcball_camera(target_arc, changed_view, projection);
    _dvz_arcball_camera(control_arc, changed_view, projection);
    mat4 before = GLM_MAT4_IDENTITY_INIT;
    mat4 after = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(target_arc, before);
    // Simultaneous input enables one-way propagation into the actively rotating target.
    DvzPointerEvent source_press = {
        .type = DVZ_POINTER_EVENT_PRESS, .button = DVZ_POINTER_BUTTON_RIGHT};
    AT(dvz_arcball_pointer(source_arc, &source_press));
    AT(dvz_arcball_pan(source_arc, (vec2){1.4f, 0.3f}) == DVZ_OK);
    DvzArcballState target_state = {0};
    AT(dvz_arcball_state(target_arc, &target_state));
    AT(fabsf(target_state.pan[0] - 1.4f) > 0.1f);
    _dvz_scene_controller_links_propagate(scene);
    AT(dvz_arcball_state(target_arc, &target_state));
    AC(target_state.pan[0], 1.4f, 1e-6f);
    AC(target_state.pan[1], 0.3f, 1e-6f);
    dvz_arcball_model(target_arc, after);
    AT(_test_mat4_close(before, after, 2e-5f));
    mat4 identity = GLM_MAT4_IDENTITY_INIT;
    mat4 pose = GLM_MAT4_IDENTITY_INIT;
    _test_arcball_eye_matrix(target_arc, identity, projection, pose);
    // The source has no world offset, so only its explicit pan remains in translation.
    AC(pose[3][0], 1.4f, 2e-5f);
    AC(pose[3][1], 0.3f, 2e-5f);
    AC(pose[3][2], 0, 2e-5f);
    // A second propagation must not accumulate or reinterpret that live rotation.
    _dvz_scene_controller_links_propagate(scene);
    dvz_arcball_model(target_arc, after);
    AT(_test_mat4_close(before, after, 2e-5f));
    // Continue the same cumulative drag: propagation must retain its press baseline.
    glm_vec2_copy((vec2){550, 220}, rotate.pos);
    AT(dvz_arcball_pointer(target_arc, &rotate));
    AT(dvz_arcball_pointer(control_arc, &rotate));
    dvz_arcball_model(control_arc, before);
    dvz_arcball_model(target_arc, after);
    AT(_test_mat4_close(before, after, 2e-5f));
    dvz_arcball_destroy(control_arc);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Default drags retain the old zero-pan mapping and physical pivot at every pan offset.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_pan_neutral_mapping_keeps_original_pivot(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    vec4 drags[] = {{400, 300, 510, 250}, {650, 180, 710, 220}, {760, 20, 790, 40}};
    vec2 pans[] = {{0, 0}, {0.7f, -0.3f}, {4, -3}};
    for (uint32_t scenario = 0; scenario < 4; scenario++)
    {
        mat4 view = GLM_MAT4_IDENTITY_INIT;
        mat4 projection = GLM_MAT4_IDENTITY_INIT;
        // The origin is deliberately not the camera's look-at point.
        glm_lookat((vec3){2, -3, 4}, (vec3){0.4f, 0.2f, 0}, (vec3){0, 0, 1}, view);
        if (scenario & 1)
            glm_ortho(-2, 2, -1.5f, 1.5f, 0.01f, 100, projection);
        else
            glm_perspective(0.72f, 800.0f / 600.0f, 0.01f, 100, projection);
        float zoom = scenario >= 2 ? 2.0f : 1.0f;
        vec4 eye = {view[3][0], view[3][1], view[3][2] + logf(zoom), view[3][3]};
        vec4 clip = {0};
        glm_mat4_mulv(projection, eye, clip);
        vec2 center = {clip[0] / clip[3], clip[1] / clip[3]};
        for (uint32_t pan_index = 0; pan_index < 3; pan_index++)
        {
            DvzArcball* actual = _dvz_arcball(800, 600, 0);
            DvzArcball* reference = _dvz_arcball(800, 600, 0);
            ANN(actual);
            ANN(reference);
            _dvz_arcball_camera(actual, view, projection);
            _dvz_arcball_camera(reference, view, projection);
            AT(dvz_arcball_zoom(actual, zoom) == DVZ_OK);
            AT(dvz_arcball_pan(actual, pans[pan_index]) == DVZ_OK);
            for (uint32_t drag_index = 0; drag_index < 3; drag_index++)
            {
                vec4* drag = &drags[drag_index];
                mat4 before = GLM_MAT4_IDENTITY_INIT;
                _test_arcball_eye_matrix(actual, view, projection, before);
                DvzPointerEvent event = {
                    .type = DVZ_POINTER_EVENT_DRAG_START,
                    .button = DVZ_POINTER_BUTTON_LEFT,
                    .pos = {(*drag)[0], (*drag)[1]},
                };
                AT(dvz_arcball_pointer(actual, &event));
                event.type = DVZ_POINTER_EVENT_DRAG;
                glm_vec2_copy(event.pos, event.content.d.press_pos);
                event.pos[0] = (*drag)[2];
                event.pos[1] = (*drag)[3];
                event.content.d.is_press_valid = true;
                AT(dvz_arcball_pointer(actual, &event));
                // Reproduce the pre-candidate zero-pan pointer path using the public rotation API.
                vec2 start = {-1 + 2 * (*drag)[0] / 800 - center[0],
                              1 - 2 * (*drag)[1] / 600 - center[1]};
                vec2 end = {-1 + 2 * (*drag)[2] / 800 - center[0],
                            1 - 2 * (*drag)[3] / 600 - center[1]};
                AT(dvz_arcball_rotate(reference, end, start) == DVZ_OK);
                mat4 expected = GLM_MAT4_IDENTITY_INIT;
                mat4 model = GLM_MAT4_IDENTITY_INIT;
                dvz_arcball_model(reference, expected);
                dvz_arcball_model(actual, model);
                AT(_test_mat4_close(expected, model, 2e-5f));
                mat4 live = GLM_MAT4_IDENTITY_INIT;
                _test_arcball_eye_matrix(actual, view, projection, live);
                for (uint32_t axis = 0; axis < 4; axis++)
                    AC(before[3][axis], live[3][axis], 2e-5f);
                event.type = DVZ_POINTER_EVENT_DRAG_STOP;
                AT(dvz_arcball_pointer(actual, &event));
                AT(dvz_arcball_end(reference) == DVZ_OK);
                mat4 committed = GLM_MAT4_IDENTITY_INIT;
                _test_arcball_eye_matrix(actual, view, projection, committed);
                AT(_test_mat4_close(live, committed, 2e-5f));
            }
            dvz_arcball_destroy(reference);
            dvz_arcball_destroy(actual);
        }
    }
    return 0;
}



/**
 * Hold cumulative pan until depth resolves, then track the pressed surface across zoom levels.
 *
 * @param suite test suite
 * @param item test item
 * @return test status
 */
int test_arcball_pan_depth_plane_tracks_surface(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    float dollies[] = {0, 1, 2, 3.1f};
    for (uint32_t scenario = 0; scenario < 4; scenario++)
    {
        for (uint32_t z = 0; z < 4; z++)
        {
            DvzArcball* arc = _dvz_arcball(800, 600, 0);
            ANN(arc);
            mat4 view = GLM_MAT4_IDENTITY_INIT;
            mat4 projection = GLM_MAT4_IDENTITY_INIT;
            glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
            if (scenario & 1)
                glm_ortho(-2, 2, -1.5f, 1.5f, 0.01f, 100, projection);
            else
                glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
            _dvz_arcball_camera(arc, view, projection);
            AT(dvz_arcball_zoom(arc, expf(dollies[z])) == DVZ_OK);
            // At the last zoom the original pivot is behind the camera, but the far surface is not.
            vec4 surface = {0, 0, z == 3 ? -0.5f : 0.5f, 1};
            DvzMVP before = {0};
            glm_mat4_copy(view, before.view);
            glm_mat4_copy(projection, before.proj);
            dvz_arcball_mvp(arc, &before);
            vec4 eye = {0}, clip_before = {0};
            glm_mat4_mulv(before.view, surface, eye);
            glm_mat4_mulv(projection, eye, clip_before);
            DvzPointerEvent event = {
                .type = DVZ_POINTER_EVENT_PRESS,
                .button = scenario >= 2 ? DVZ_POINTER_BUTTON_MIDDLE : DVZ_POINTER_BUTTON_RIGHT,
                .pos = {400, 300},
            };
            AT(dvz_arcball_pointer(arc, &event));
            _dvz_arcball_pan_depth_wait(arc);
            uint64_t epoch = arc->pan_epoch;
            event.type = DVZ_POINTER_EVENT_DRAG_START;
            AT(dvz_arcball_pointer(arc, &event));
            event.type = DVZ_POINTER_EVENT_DRAG;
            event.content.d.is_press_valid = true;
            glm_vec2_copy((vec2){400, 300}, event.content.d.press_pos);
            glm_vec2_copy((vec2){20, -15}, event.content.d.shift);
            AT(dvz_arcball_pointer(arc, &event));
            glm_vec2_copy((vec2){40, -30}, event.content.d.shift);
            AT(dvz_arcball_pointer(arc, &event));
            AC(arc->pan[0], 0, 1e-6f);
            AC(arc->pan[1], 0, 1e-6f);
            if (scenario >= 2)
            {
                event.type = DVZ_POINTER_EVENT_DRAG_STOP;
                AT(dvz_arcball_pointer(arc, &event));
            }
            _dvz_arcball_pan_depth_resolve(arc, clip_before[3]);
            AT(!arc->pan_depth_pending);
            AT(arc->pan_epoch == epoch);
            DvzMVP after = {0};
            glm_mat4_copy(view, after.view);
            glm_mat4_copy(projection, after.proj);
            dvz_arcball_mvp(arc, &after);
            vec4 clip_after = {0};
            glm_mat4_mulv(after.view, surface, eye);
            glm_mat4_mulv(projection, eye, clip_after);
            AC(400 * (clip_after[0] / clip_after[3] - clip_before[0] / clip_before[3]), 40, 1e-3f);
            AC(300 * (clip_after[1] / clip_after[3] - clip_before[1] / clip_before[3]), 30, 1e-3f);
            if (scenario < 2)
            {
                event.type = DVZ_POINTER_EVENT_DRAG_STOP;
                AT(dvz_arcball_pointer(arc, &event));
            }
            AT(!arc->pan_plane_active);
            AC(arc->pan_center[0], arc->pan[0], 1e-6f);
            _dvz_arcball_pan_depth_wait(arc);
            AT(dvz_arcball_reset(arc) == DVZ_OK);
            AT(arc->pan_epoch != epoch);
            _dvz_arcball_pan_depth_resolve(arc, clip_before[3]);
            AC(arc->pan[0], 0, 1e-6f);
            dvz_arcball_destroy(arc);
        }
    }
    return 0;
}



/**
 * Screen pan moves every projected depth by the same pixels without changing the camera or model.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_screen_pan_tracks_pixels_at_all_depths(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const float dollies[] = {0, 1, 2, 2.8f, 3.1f};
    for (uint32_t orthographic = 0; orthographic < 2; orthographic++)
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        DvzCameraDesc camera = dvz_camera_desc();
        glm_vec3_copy((vec3){0, 0, 3}, camera.view.eye);
        glm_vec3_zero(camera.view.target);
        camera.projection.type = orthographic ? DVZ_CAMERA_ORTHOGRAPHIC : DVZ_CAMERA_PERSPECTIVE;
        camera.projection.fov_y = 0.72f;
        camera.projection.ortho_height = 4;
        camera.projection.near_clip = 0.01f;
        camera.projection.far_clip = 100;
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN;
        DvzController* controller = dvz_arcball(scene, &desc);
        ANN(controller);
        DvzArcball* arc = dvz_controller_arcball(controller);
        ANN(arc);
        AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == DVZ_OK);
        AT(dvz_arcball_initial(arc, (vec3){0.1f, -0.15f, 0.05f}) == DVZ_OK);
        DvzInputRouter* router = dvz_input_router();
        ANN(router);
        AT(dvz_panel_connect_input(panel, router) == DVZ_OK);
        // Even an eligible context mesh must not enqueue a navigation-depth query in this mode.
        DvzVisual* mesh = dvz_mesh(scene, 0);
        ANN(mesh);
        AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
        DvzMVP initial = {0};
        _scene_panel_apply_mvp(panel, &initial);
        for (uint32_t z = 0; z < 5; z++)
        {
            AT(dvz_arcball_reset(arc) == DVZ_OK);
            AT(dvz_arcball_zoom(arc, expf(dollies[z])) == DVZ_OK);
            DvzMVP before = {0};
            _scene_panel_apply_mvp(panel, &before);
            vec4 points[3] = {{0}};
            vec4 clip_before[3] = {{0}};
            float front_z = fminf(0.5f, 3 - dollies[z] - 0.2f);
            for (uint32_t point = 0; point < 3; point++)
            {
                glm_vec4_copy(
                    (vec4){0.01f * point, 0.02f * point, front_z - 0.7f * point, 1},
                    points[point]);
                vec4 model = {0}, eye = {0};
                glm_mat4_mulv(before.model, points[point], model);
                glm_mat4_mulv(before.view, model, eye);
                glm_mat4_mulv(before.proj, eye, clip_before[point]);
                AT(clip_before[point][3] > 0);
            }
            DvzInputEvent event = {.type = DVZ_INPUT_EVENT_POINTER};
            DvzPointerEvent* pointer = &event.content.pointer;
            pointer->type = DVZ_POINTER_EVENT_PRESS;
            pointer->button = z % 2 ? DVZ_POINTER_BUTTON_MIDDLE : DVZ_POINTER_BUTTON_RIGHT;
            glm_vec2_copy((vec2){400, 300}, pointer->pos);
            dvz_input_emit_event(router, &event);
            pointer->type = DVZ_POINTER_EVENT_DRAG_START;
            glm_vec2_copy(pointer->pos, pointer->content.d.press_pos);
            pointer->content.d.is_press_valid = true;
            dvz_input_emit_event(router, &event);
            AT(!arc->pan_depth_pending);
            AT(scene->pending_query_count == 0);
            pointer->type = DVZ_POINTER_EVENT_DRAG;
            glm_vec2_copy((vec2){20, -15}, pointer->content.d.shift);
            glm_vec2_add(pointer->content.d.press_pos, pointer->content.d.shift, pointer->pos);
            dvz_input_emit_event(router, &event);
            glm_vec2_copy((vec2){40, -30}, pointer->content.d.shift);
            glm_vec2_add(pointer->content.d.press_pos, pointer->content.d.shift, pointer->pos);
            dvz_input_emit_event(router, &event);
            DvzMVP after = {0};
            _scene_panel_apply_mvp(panel, &after);
            AT(_test_mat4_close(before.model, after.model, 1e-6f));
            AT(_test_mat4_close(before.view, after.view, 1e-6f));
            for (uint32_t point = 0; point < 3; point++)
            {
                vec4 model = {0}, eye = {0}, clip = {0};
                glm_mat4_mulv(after.model, points[point], model);
                glm_mat4_mulv(after.view, model, eye);
                glm_mat4_mulv(after.proj, eye, clip);
                float dx = 400 * (clip[0] / clip[3] -
                                  clip_before[point][0] / clip_before[point][3]);
                float dy = 300 * (clip[1] / clip[3] -
                                  clip_before[point][1] / clip_before[point][3]);
                AC(dx, 40, 1e-3f);
                AC(dy, 30, 1e-3f);
                AC(clip[2], clip_before[point][2], 1e-6f);
                AC(clip[3], clip_before[point][3], 1e-6f);
            }
            pointer->type = DVZ_POINTER_EVENT_DRAG_STOP;
            dvz_input_emit_event(router, &event);
            DvzMVP stopped = {0};
            _scene_panel_apply_mvp(panel, &stopped);
            AT(_test_mat4_close(after.proj, stopped.proj, 1e-6f));
            AT(dvz_arcball_reset(arc) == DVZ_OK);
            DvzMVP reset = {0};
            _scene_panel_apply_mvp(panel, &reset);
            AT(_test_mat4_close(initial.model, reset.model, 1e-6f));
            AT(_test_mat4_close(initial.view, reset.view, 1e-6f));
            AT(_test_mat4_close(initial.proj, reset.proj, 1e-6f));
        }
        dvz_scene_destroy(scene);
        dvz_input_router_destroy(router);
    }
    return 0;
}



/**
 * Reject combining screen-space pan with a physically rebased orbit target.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_screen_pan_rejects_viewport_orbit(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_VIEWPORT_ORBIT;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&desc) == NULL);
    DvzScene* scene = dvz_scene();
    ANN(scene);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball(scene, &desc) == NULL);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Screen-pan links propagate clip offsets and reject mixing incompatible pan units.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_screen_pan_link_units(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN;
    DvzController* source = dvz_arcball(scene, &desc);
    DvzController* target = dvz_arcball(scene, &desc);
    DvzController* legacy = dvz_arcball(scene, NULL);
    ANN(source);
    ANN(target);
    ANN(legacy);
    DvzArcball* source_arc = dvz_controller_arcball(source);
    DvzArcball* target_arc = dvz_controller_arcball(target);
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    _dvz_arcball_camera(source_arc, view, projection);
    _dvz_arcball_camera(target_arc, view, projection);
    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_PAN, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    const vec2 offsets[] = {{0.3f, -0.2f}, {-0.4f, 0.1f}, {0, 0}};
    for (uint32_t i = 0; i < 3; i++)
    {
        vec2 pan = {offsets[i][0], offsets[i][1]};
        AT(dvz_arcball_pan(source_arc, pan) == DVZ_OK);
        _dvz_scene_controller_links_propagate(scene);
        DvzMVP source_mvp = {0}, target_mvp = {0};
        glm_mat4_copy(view, source_mvp.view);
        glm_mat4_copy(view, target_mvp.view);
        glm_mat4_copy(projection, source_mvp.proj);
        glm_mat4_copy(projection, target_mvp.proj);
        dvz_arcball_mvp(source_arc, &source_mvp);
        dvz_arcball_mvp(target_arc, &target_mvp);
        AT(_test_mat4_close(source_mvp.proj, target_mvp.proj, 1e-6f));
        AT(_test_mat4_close(view, target_mvp.view, 1e-6f));
        DvzArcballState state = {0};
        AT(dvz_arcball_state(target_arc, &state));
        AC(state.pan[0], offsets[i][0], 1e-6f);
        AC(state.pan[1], offsets[i][1], 1e-6f);
    }
    AT(dvz_controller_link(
           scene, source, legacy, DVZ_CONTROLLER_LINK_PAN, DVZ_CONTROLLER_LINK_ONE_WAY) == NULL);
    AT(dvz_controller_link(
           scene, legacy, source, DVZ_CONTROLLER_LINK_PAN, DVZ_CONTROLLER_LINK_TWO_WAY) == NULL);
    AT(dvz_controller_link(
           scene, source, legacy, DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ROTATION,
           DVZ_CONTROLLER_LINK_ONE_WAY) == NULL);
    // Orientation remains compatible: a screen-pan workspace can still drive a centered gizmo.
    DvzControllerLink* rotation = dvz_controller_link(
        scene, source, legacy, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(rotation);
    AT(dvz_arcball_set(source_arc, (vec3){0.2f, -0.3f, 0.4f}) == DVZ_OK);
    _dvz_scene_controller_links_propagate(scene);
    mat4 source_model = GLM_MAT4_IDENTITY_INIT;
    mat4 legacy_model = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(source_arc, source_model);
    dvz_arcball_model(dvz_controller_arcball(legacy), legacy_model);
    AT(_test_mat4_close(source_model, legacy_model, 1e-6f));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Project one object-space point through a public controller MVP.
 *
 * @param mvp effective MVP
 * @param point object-space point
 * @param out normalized device coordinates
 */
static void _test_arcball_project_ndc(DvzMVP* mvp, vec4 point, vec3 out)
{
    vec4 model = {0}, eye = {0}, clip = {0};
    glm_mat4_mulv(mvp->model, point, model);
    glm_mat4_mulv(mvp->view, model, eye);
    glm_mat4_mulv(mvp->proj, eye, clip);
    for (uint32_t axis = 0; axis < 3; axis++)
        out[axis] = clip[axis] / clip[3];
}



/**
 * Zoom a panned scene along the viewport-center ray and retain exact screen pan afterward.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_screen_pan_zoom_follows_viewport_center(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t scenario = 0; scenario < 3; scenario++)
    {
        const bool tilted = scenario == 1;
        const bool orthographic = scenario == 2;
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        DvzCameraDesc camera = dvz_camera_desc();
        glm_vec3_copy(tilted ? (vec3){2, -3, 4} : (vec3){0, 0, 3}, camera.view.eye);
        glm_vec3_copy(tilted ? (vec3){0, 0, 1} : (vec3){0, 1, 0}, camera.view.up);
        glm_vec3_zero(camera.view.target);
        camera.projection.type = orthographic ? DVZ_CAMERA_ORTHOGRAPHIC : DVZ_CAMERA_PERSPECTIVE;
        camera.projection.ortho_height = 4;
        camera.projection.fov_y = 0.72f;
        camera.projection.near_clip = 0.01f;
        camera.projection.far_clip = 100;
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN;
        DvzController* controller = dvz_arcball(scene, &desc);
        ANN(controller);
        DvzArcball* arc = dvz_controller_arcball(controller);
        AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == DVZ_OK);
        AT(dvz_arcball_initial(arc, (vec3){0.1f, -0.15f, 0.05f}) == DVZ_OK);
        DvzInputRouter* router = dvz_input_router();
        ANN(router);
        AT(dvz_panel_connect_input(panel, router) == DVZ_OK);
        DvzMVP initial = {0};
        _scene_panel_apply_mvp(panel, &initial);
        for (uint32_t cycle = 0; cycle < 3; cycle++)
        {
            DvzInputEvent event = {.type = DVZ_INPUT_EVENT_POINTER};
            DvzPointerEvent* pointer = &event.content.pointer;
            pointer->type = DVZ_POINTER_EVENT_PRESS;
            pointer->button = DVZ_POINTER_BUTTON_RIGHT;
            glm_vec2_copy((vec2){400, 300}, pointer->pos);
            dvz_input_emit_event(router, &event);
            pointer->type = DVZ_POINTER_EVENT_DRAG_START;
            glm_vec2_copy(pointer->pos, pointer->content.d.press_pos);
            pointer->content.d.is_press_valid = true;
            dvz_input_emit_event(router, &event);
            pointer->type = DVZ_POINTER_EVENT_DRAG;
            glm_vec2_copy(
                (vec2){80 - 20.0f * cycle, -45 + 15.0f * cycle}, pointer->content.d.shift);
            glm_vec2_add(pointer->content.d.press_pos, pointer->content.d.shift, pointer->pos);
            dvz_input_emit_event(router, &event);
            pointer->type = DVZ_POINTER_EVENT_DRAG_STOP;
            dvz_input_emit_event(router, &event);
            DvzMVP before = {0};
            _scene_panel_apply_mvp(panel, &before);
            mat4 eye_from_object = GLM_MAT4_IDENTITY_INIT;
            mat4 clip_from_object = GLM_MAT4_IDENTITY_INIT;
            mat4 inverse_clip = GLM_MAT4_IDENTITY_INIT;
            glm_mat4_mul(before.view, before.model, eye_from_object);
            glm_mat4_mul(before.proj, eye_from_object, clip_from_object);
            glm_mat4_inv(clip_from_object, inverse_clip);
            const float depths[] = {1.2f, 2.0f, 3.5f};
            vec4 centered[3] = {{0}};
            vec4 off_center = {0};
            for (uint32_t depth = 0; depth < 3; depth++)
            {
                vec4 clip = {0};
                glm_mat4_mulv(before.proj, (vec4){0, 0, -depths[depth], 1}, clip);
                float ndc_z = clip[2] / clip[3];
                glm_mat4_mulv(inverse_clip, (vec4){0, 0, ndc_z, 1}, centered[depth]);
                glm_vec4_scale(centered[depth], 1 / centered[depth][3], centered[depth]);
                if (depth == 1)
                {
                    glm_mat4_mulv(inverse_clip, (vec4){0.25f, -0.2f, ndc_z, 1}, off_center);
                    glm_vec4_scale(off_center, 1 / off_center[3], off_center);
                }
            }
            vec3 off_before = {0};
            _test_arcball_project_ndc(&before, off_center, off_before);
            pointer->type = DVZ_POINTER_EVENT_WHEEL;
            glm_vec2_copy((vec2){0, 2}, pointer->content.w.dir);
            dvz_input_emit_event(router, &event);
            DvzMVP zoomed = {0};
            _scene_panel_apply_mvp(panel, &zoomed);
            AT(_test_mat4_close(before.model, zoomed.model, 1e-6f));
            AT(_test_mat4_close(before.proj, zoomed.proj, 1e-6f));
            for (uint32_t depth = 0; depth < 3; depth++)
            {
                vec3 ndc = {0};
                _test_arcball_project_ndc(&zoomed, centered[depth], ndc);
                AC(ndc[0], 0, 3e-4f);
                AC(ndc[1], 0, 3e-4f);
            }
            vec3 off_after = {0};
            _test_arcball_project_ndc(&zoomed, off_center, off_after);
            if (orthographic)
            {
                AC(off_after[0], off_before[0], 1e-5f);
                AC(off_after[1], off_before[1], 1e-5f);
                AC(zoomed.view[3][0], before.view[3][0], 1e-5f);
                AC(zoomed.view[3][1], before.view[3][1], 1e-5f);
            }
            else
            {
                AT(off_after[0] > off_before[0] + 1e-4f);
                AT(off_after[1] < off_before[1] - 1e-4f);
            }
            pointer->content.w.dir[1] = -2;
            dvz_input_emit_event(router, &event);
            DvzMVP reversed = {0};
            _scene_panel_apply_mvp(panel, &reversed);
            AT(_test_mat4_close(before.view, reversed.view, 2e-5f));
            AT(_test_mat4_close(before.proj, reversed.proj, 1e-6f));
            pointer->content.w.dir[1] = 2;
            dvz_input_emit_event(router, &event);
            // Panning after the new zoom must still move every depth by precisely the drag.
            pointer->type = DVZ_POINTER_EVENT_DRAG_START;
            glm_vec2_copy((vec2){400, 300}, pointer->pos);
            glm_vec2_copy(pointer->pos, pointer->content.d.press_pos);
            pointer->content.d.is_press_valid = true;
            dvz_input_emit_event(router, &event);
            pointer->type = DVZ_POINTER_EVENT_DRAG;
            glm_vec2_copy((vec2){20, -15}, pointer->content.d.shift);
            glm_vec2_add(pointer->content.d.press_pos, pointer->content.d.shift, pointer->pos);
            dvz_input_emit_event(router, &event);
            DvzMVP panned = {0};
            _scene_panel_apply_mvp(panel, &panned);
            for (uint32_t depth = 0; depth < 3; depth++)
            {
                vec3 old_ndc = {0}, new_ndc = {0};
                _test_arcball_project_ndc(&zoomed, centered[depth], old_ndc);
                _test_arcball_project_ndc(&panned, centered[depth], new_ndc);
                AC(400 * (new_ndc[0] - old_ndc[0]), 20, 1e-3f);
                AC(300 * (new_ndc[1] - old_ndc[1]), 15, 1e-3f);
            }
            pointer->type = DVZ_POINTER_EVENT_DRAG_STOP;
            dvz_input_emit_event(router, &event);
        }
        AT(dvz_arcball_reset(arc) == DVZ_OK);
        DvzMVP reset = {0};
        _scene_panel_apply_mvp(panel, &reset);
        AT(_test_mat4_close(initial.model, reset.model, 1e-6f));
        AT(_test_mat4_close(initial.view, reset.view, 2e-5f));
        AT(_test_mat4_close(initial.proj, reset.proj, 1e-6f));
        dvz_scene_destroy(scene);
        dvz_input_router_destroy(router);
    }
    return 0;
}



/**
 * Legacy zoom keeps its original view-plane translation and projection after panning.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_default_zoom_preserves_view_plane(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzArcball* arc = _dvz_arcball(800, 600, 0);
    ANN(arc);
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    _dvz_arcball_camera(arc, view, projection);
    AT(dvz_arcball_pan(arc, (vec2){0.4f, -0.3f}) == DVZ_OK);
    DvzMVP before = {0};
    glm_mat4_copy(view, before.view);
    glm_mat4_copy(projection, before.proj);
    dvz_arcball_mvp(arc, &before);
    DvzPointerEvent wheel = {.type = DVZ_POINTER_EVENT_WHEEL, .content.w.dir = {0, 2}};
    AT(dvz_arcball_pointer(arc, &wheel));
    DvzMVP after = {0};
    glm_mat4_copy(view, after.view);
    glm_mat4_copy(projection, after.proj);
    dvz_arcball_mvp(arc, &after);
    AC(after.view[3][0], before.view[3][0], 1e-6f);
    AC(after.view[3][1], before.view[3][1], 1e-6f);
    AT(after.view[3][2] > before.view[3][2]);
    AT(_test_mat4_close(before.proj, after.proj, 1e-6f));
    AT(_test_mat4_close(before.model, after.model, 1e-6f));
    dvz_arcball_destroy(arc);
    return 0;
}



/**
 * Copy centered-wheel lateral offsets only between compatible screen-pan controllers.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_screen_pan_zoom_link_offsets(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t mode = 0; mode < 4; mode++)
    {
        const bool source_screen = (mode & 1) != 0;
        const bool target_screen = (mode & 2) != 0;
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzArcballDesc source_desc = dvz_arcball_desc();
        DvzArcballDesc target_desc = dvz_arcball_desc();
        source_desc.controller_flags = source_screen ? DVZ_ARCBALL_FLAGS_SCREEN_PAN : 0;
        target_desc.controller_flags = target_screen ? DVZ_ARCBALL_FLAGS_SCREEN_PAN : 0;
        DvzController* source = dvz_arcball(scene, &source_desc);
        DvzController* target = dvz_arcball(scene, &target_desc);
        ANN(source);
        ANN(target);
        DvzArcball* source_arc = dvz_controller_arcball(source);
        DvzArcball* target_arc = dvz_controller_arcball(target);
        mat4 view = GLM_MAT4_IDENTITY_INIT;
        mat4 projection = GLM_MAT4_IDENTITY_INIT;
        glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
        glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
        _dvz_arcball_camera(source_arc, view, projection);
        _dvz_arcball_camera(target_arc, view, projection);
        AT(dvz_arcball_pan(source_arc, (vec2){0.4f, -0.3f}) == DVZ_OK);
        AT(dvz_arcball_pan(target_arc, (vec2){-0.25f, 0.2f}) == DVZ_OK);
        DvzPointerEvent wheel = {.type = DVZ_POINTER_EVENT_WHEEL, .content.w.dir = {0, 1}};
        AT(dvz_arcball_pointer(target_arc, &wheel));
        wheel.content.w.dir[1] = 2;
        AT(dvz_arcball_pointer(source_arc, &wheel));
        DvzMVP source_mvp = {0}, target_before = {0};
        glm_mat4_copy(view, source_mvp.view);
        glm_mat4_copy(view, target_before.view);
        glm_mat4_copy(projection, source_mvp.proj);
        glm_mat4_copy(projection, target_before.proj);
        dvz_arcball_mvp(source_arc, &source_mvp);
        dvz_arcball_mvp(target_arc, &target_before);
        DvzControllerLink* link = dvz_controller_link(
            scene, source, target, DVZ_CONTROLLER_LINK_ZOOM, DVZ_CONTROLLER_LINK_ONE_WAY);
        ANN(link);
        _dvz_scene_controller_links_propagate(scene);
        DvzMVP target_after = {0};
        glm_mat4_copy(view, target_after.view);
        glm_mat4_copy(projection, target_after.proj);
        dvz_arcball_mvp(target_arc, &target_after);
        const bool compatible = source_screen && target_screen;
        for (uint32_t axis = 0; axis < 2; axis++)
        {
            float expected = compatible ? source_mvp.view[3][axis] : target_before.view[3][axis];
            AC(target_after.view[3][axis], expected, 1e-6f);
        }
        AC(target_after.view[3][2], source_mvp.view[3][2], 1e-6f);
        AT(_test_mat4_close(target_after.proj, target_before.proj, 1e-6f));
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Resolve viewport-centered wheel motion through a non-symmetric camera frustum.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_screen_pan_zoom_off_axis_projection(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN;
    DvzArcball* arc = dvz_arcball_create(&desc);
    ANN(arc);
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_frustum(-0.015f, 0.025f, -0.012f, 0.018f, 0.01f, 100, projection);
    _dvz_arcball_camera(arc, view, projection);
    AT(dvz_arcball_pan(arc, (vec2){0.4f, -0.2f}) == DVZ_OK);
    DvzMVP before = {0};
    glm_mat4_copy(view, before.view);
    glm_mat4_copy(projection, before.proj);
    dvz_arcball_mvp(arc, &before);
    mat4 combined = GLM_MAT4_IDENTITY_INIT;
    mat4 inverse = GLM_MAT4_IDENTITY_INIT;
    glm_mat4_mul(before.proj, before.view, combined);
    glm_mat4_inv(combined, inverse);
    vec4 centered[2] = {{0}};
    for (uint32_t i = 0; i < 2; i++)
    {
        vec4 clip = {0};
        glm_mat4_mulv(before.proj, (vec4){0, 0, -1.5f - 2 * i, 1}, clip);
        glm_mat4_mulv(inverse, (vec4){0, 0, clip[2] / clip[3], 1}, centered[i]);
        glm_vec4_scale(centered[i], 1 / centered[i][3], centered[i]);
    }
    DvzPointerEvent wheel = {.type = DVZ_POINTER_EVENT_WHEEL, .content.w.dir = {0, 2}};
    AT(dvz_arcball_pointer(arc, &wheel));
    DvzMVP after = {0};
    glm_mat4_copy(view, after.view);
    glm_mat4_copy(projection, after.proj);
    dvz_arcball_mvp(arc, &after);
    for (uint32_t i = 0; i < 2; i++)
    {
        vec3 ndc = {0};
        _test_arcball_project_ndc(&after, centered[i], ndc);
        AC(ndc[0], 0, 5e-4f);
        AC(ndc[1], 0, 5e-4f);
    }
    wheel.content.w.dir[1] = -2;
    AT(dvz_arcball_pointer(arc, &wheel));
    DvzMVP reversed = {0};
    glm_mat4_copy(view, reversed.view);
    glm_mat4_copy(projection, reversed.proj);
    dvz_arcball_mvp(arc, &reversed);
    AT(_test_mat4_close(before.view, reversed.view, 2e-5f));
    AT(_test_mat4_close(before.proj, reversed.proj, 1e-6f));
    dvz_arcball_destroy(arc);
    return 0;
}



/**
 * Capture an arcball MVP from its unmodified camera matrices.
 *
 * @param arc arcball
 * @param view camera view
 * @param projection camera projection
 * @param out effective controller MVP
 */
static void _test_arcball_snapshot(DvzArcball* arc, mat4 view, mat4 projection, DvzMVP* out)
{
    *out = (DvzMVP){0};
    glm_mat4_copy(view, out->view);
    glm_mat4_copy(projection, out->proj);
    dvz_arcball_mvp(arc, out);
}



/**
 * Observe adaptive pivot weight through its rendered translation, including smooth endpoints.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_adaptive_orbit_transition(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    const float dollies[] = {0, 0.001f, 0.01f, 0.5f, 1, 1.5f, 1.99f, 1.999f, 2};
    float weights[9] = {0};
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    for (uint32_t sample = 0; sample < 9; sample++)
    {
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
        DvzArcball* arc = dvz_arcball_create(&desc);
        ANN(arc);
        _dvz_arcball_camera(arc, view, projection);
        AT(dvz_arcball_pan(arc, (vec2){0.8f, -0.4f}) == DVZ_OK);
        AT(dvz_arcball_zoom(arc, expf(dollies[sample])) == DVZ_OK);
        DvzMVP before = {0}, started = {0}, after = {0}, stopped = {0};
        _test_arcball_snapshot(arc, view, projection, &before);
        mat4 inverse = GLM_MAT4_IDENTITY_INIT;
        glm_mat4_inv(before.view, inverse);
        const float eye_z = before.view[3][2];
        // Solve this known perspective projection's zero-X/Y plane without depth cancellation.
        vec4 center_eye = {
            -before.proj[2][0] * eye_z / before.proj[0][0],
            -before.proj[2][1] * eye_z / before.proj[1][1], eye_z, 1};
        vec4 center = {0};
        glm_mat4_mulv(inverse, center_eye, center);
        DvzPointerEvent event = {
            .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_LEFT,
            .pos = {400, 300},
        };
        AT(dvz_arcball_pointer(arc, &event));
        _test_arcball_snapshot(arc, view, projection, &started);
        AT(_test_mat4_close(before.model, started.model, 1e-6f));
        AT(_test_mat4_close(before.view, started.view, 1e-6f));
        AT(_test_mat4_close(before.proj, started.proj, 1e-6f));
        event.type = DVZ_POINTER_EVENT_DRAG;
        glm_vec2_copy(event.pos, event.content.d.press_pos);
        glm_vec2_copy((vec2){500, 260}, event.pos);
        event.content.d.is_press_valid = true;
        AT(dvz_arcball_pointer(arc, &event));
        _test_arcball_snapshot(arc, view, projection, &after);
        vec4 rotated_center = {0};
        glm_mat4_mulv(after.model, center, rotated_center);
        vec3 full_delta = {0}, actual_delta = {0};
        for (uint32_t axis = 0; axis < 3; axis++)
        {
            full_delta[axis] = center[axis] - rotated_center[axis];
            actual_delta[axis] = after.view[3][axis] - before.view[3][axis];
        }
        float denominator = glm_vec3_dot(full_delta, full_delta);
        AT(denominator > 1e-3f);
        weights[sample] = glm_vec3_dot(actual_delta, full_delta) / denominator;
        for (uint32_t axis = 0; axis < 3; axis++)
            AC(actual_delta[axis], weights[sample] * full_delta[axis], 2e-4f);
        AT(weights[sample] >= -1e-5f && weights[sample] <= 1.0002f);
        if (sample)
            AT(weights[sample] + 2e-5f >= weights[sample - 1]);
        vec3 anchor_before = {0}, anchor_after = {0};
        vec4 anchor = {0, 0, 0, 1};
        if (sample == 8)
            glm_vec4_copy(center, anchor);
        _test_arcball_project_ndc(&before, anchor, anchor_before);
        _test_arcball_project_ndc(&after, anchor, anchor_after);
        if (sample == 0 || sample == 8)
            for (uint32_t axis = 0; axis < 3; axis++)
                AC(anchor_before[axis], anchor_after[axis], 3e-4f);
        event.type = DVZ_POINTER_EVENT_DRAG_STOP;
        AT(dvz_arcball_pointer(arc, &event));
        _test_arcball_snapshot(arc, view, projection, &stopped);
        AT(_test_mat4_close(after.model, stopped.model, 1e-6f));
        AT(_test_mat4_close(after.view, stopped.view, 1e-6f));
        dvz_arcball_destroy(arc);
    }
    AC(weights[0], 0, 1e-6f);
    AC(weights[8], 1, 2e-4f);
    AT(weights[4] > 0.1f && weights[4] < 0.9f);
    // The measured response approaches a zero derivative at both transition boundaries.
    AT(fabsf(weights[1] - weights[0]) / 0.001f < 0.02f);
    AT(fabsf(weights[8] - weights[7]) / 0.001f < 0.02f);
    return 0;
}



/**
 * Keep a finite visible pivot at deep zoom and return to the anatomical center on zoom-out.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_adaptive_orbit_depth_and_history(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    const float dollies[] = {2, 3.1f, 5};
    for (uint32_t sample = 0; sample < 3; sample++)
    {
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
        DvzArcball* arc = dvz_arcball_create(&desc);
        ANN(arc);
        _dvz_arcball_camera(arc, view, projection);
        DvzMVP initial = {0};
        _test_arcball_snapshot(arc, view, projection, &initial);
        AT(dvz_arcball_pan(arc, (vec2){0.8f, -0.4f}) == DVZ_OK);
        AT(dvz_arcball_zoom(arc, expf(dollies[sample])) == DVZ_OK);
        DvzMVP before = {0};
        _test_arcball_snapshot(arc, view, projection, &before);
        float eye_z = sample == 0 ? -1.0f : -0.3f;
        vec4 center_eye = {-before.proj[2][0] * eye_z / before.proj[0][0],
                           -before.proj[2][1] * eye_z / before.proj[1][1], eye_z, 1};
        mat4 inverse = GLM_MAT4_IDENTITY_INIT;
        glm_mat4_inv(before.view, inverse);
        vec4 center = {0};
        glm_mat4_mulv(inverse, center_eye, center);
        DvzPointerEvent event = {
            .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_LEFT,
            .pos = {400, 300},
        };
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP started = {0};
        _test_arcball_snapshot(arc, view, projection, &started);
        AT(_test_mat4_close(before.model, started.model, 1e-6f));
        AT(_test_mat4_close(before.view, started.view, 1e-6f));
        event.type = DVZ_POINTER_EVENT_DRAG;
        glm_vec2_copy(event.pos, event.content.d.press_pos);
        glm_vec2_copy((vec2){500, 260}, event.pos);
        event.content.d.is_press_valid = true;
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP after = {0};
        _test_arcball_snapshot(arc, view, projection, &after);
        vec3 fixed = {0};
        _test_arcball_project_ndc(&after, center, fixed);
        AC(fixed[0], 0, 2e-4f);
        AC(fixed[1], 0, 2e-4f);
        AT(fixed[2] > -1 && fixed[2] < 1);
        for (uint32_t col = 0; col < 4; col++)
            for (uint32_t row = 0; row < 4; row++)
                AT(isfinite(after.model[col][row]) && isfinite(after.view[col][row]));
        event.type = DVZ_POINTER_EVENT_DRAG_STOP;
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP stopped = {0};
        _test_arcball_snapshot(arc, view, projection, &stopped);
        AT(_test_mat4_close(after.model, stopped.model, 1e-6f));
        AT(_test_mat4_close(after.view, stopped.view, 1e-6f));
        AT(dvz_arcball_zoom(arc, 1) == DVZ_OK);
        DvzMVP shallow_before = {0};
        _test_arcball_snapshot(arc, view, projection, &shallow_before);
        vec3 anatomical_before = {0}, anatomical_after = {0};
        _test_arcball_project_ndc(&shallow_before, (vec4){0, 0, 0, 1}, anatomical_before);
        event.type = DVZ_POINTER_EVENT_DRAG_START;
        glm_vec2_copy((vec2){430, 280}, event.pos);
        AT(dvz_arcball_pointer(arc, &event));
        event.type = DVZ_POINTER_EVENT_DRAG;
        glm_vec2_copy(event.pos, event.content.d.press_pos);
        glm_vec2_copy((vec2){510, 240}, event.pos);
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP shallow_after = {0};
        _test_arcball_snapshot(arc, view, projection, &shallow_after);
        _test_arcball_project_ndc(&shallow_after, (vec4){0, 0, 0, 1}, anatomical_after);
        for (uint32_t axis = 0; axis < 3; axis++)
            AC(anatomical_before[axis], anatomical_after[axis], 2e-4f);
        AT(dvz_arcball_reset(arc) == DVZ_OK);
        DvzMVP reset = {0};
        _test_arcball_snapshot(arc, view, projection, &reset);
        AT(_test_mat4_close(initial.model, reset.model, 1e-6f));
        AT(_test_mat4_close(initial.view, reset.view, 1e-6f));
        AT(_test_mat4_close(initial.proj, reset.proj, 1e-6f));
        dvz_arcball_destroy(arc);
    }
    return 0;
}



/**
 * Preserve exact legacy rotation for unframed and orthographic adaptive controllers.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_adaptive_orbit_preserves_legacy_mapping(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t scenario = 0; scenario < 3; scenario++)
    {
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
        DvzArcball* adaptive = dvz_arcball_create(&desc);
        desc.controller_flags = scenario < 2 ? 0 : DVZ_ARCBALL_FLAGS_SCREEN_PAN;
        DvzArcball* reference = dvz_arcball_create(&desc);
        ANN(adaptive);
        ANN(reference);
        mat4 view = GLM_MAT4_IDENTITY_INIT;
        mat4 projection = GLM_MAT4_IDENTITY_INIT;
        glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
        if (scenario == 2)
            glm_ortho(-2, 2, -1.5f, 1.5f, 0.01f, 100, projection);
        else
            glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
        _dvz_arcball_camera(adaptive, view, projection);
        _dvz_arcball_camera(reference, view, projection);
        float zoom = scenario == 0 ? expf(1.5f) : expf(3.1f);
        AT(dvz_arcball_zoom(adaptive, zoom) == DVZ_OK);
        AT(dvz_arcball_zoom(reference, zoom) == DVZ_OK);
        if (scenario == 2)
        {
            AT(dvz_arcball_pan(adaptive, (vec2){0.8f, -0.4f}) == DVZ_OK);
            AT(dvz_arcball_pan(reference, (vec2){0.8f, -0.4f}) == DVZ_OK);
        }
        for (uint32_t cycle = 0; cycle < 2; cycle++)
        {
            DvzPointerEvent event = {
                .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_LEFT,
                .pos = {650, 180},
            };
            AT(dvz_arcball_pointer(adaptive, &event));
            AT(dvz_arcball_pointer(reference, &event));
            event.type = DVZ_POINTER_EVENT_DRAG;
            glm_vec2_copy(event.pos, event.content.d.press_pos);
            glm_vec2_copy((vec2){710, 220}, event.pos);
            event.content.d.is_press_valid = true;
            AT(dvz_arcball_pointer(adaptive, &event));
            AT(dvz_arcball_pointer(reference, &event));
            DvzMVP actual = {0}, expected = {0};
            _test_arcball_snapshot(adaptive, view, projection, &actual);
            _test_arcball_snapshot(reference, view, projection, &expected);
            AT(_test_mat4_close(actual.model, expected.model, 1e-6f));
            AT(_test_mat4_close(actual.view, expected.view, 1e-6f));
            for (uint32_t axis = 0; axis < 4; axis++)
                AC(adaptive->rotation[axis], reference->rotation[axis], 1e-6f);
            event.type = DVZ_POINTER_EVENT_DRAG_STOP;
            AT(dvz_arcball_pointer(adaptive, &event));
            AT(dvz_arcball_pointer(reference, &event));
        }
        dvz_arcball_destroy(adaptive);
        dvz_arcball_destroy(reference);
    }
    return 0;
}



/**
 * Validate adaptive policy flags and custom transition ratios before creating controllers.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_adaptive_orbit_validation(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&desc) == NULL);
    desc.controller_flags |= DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_VIEWPORT_ORBIT;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&desc) == NULL);
    const vec2 invalid[] = {
        {-1, 3}, {1, -3}, {2, 2}, {3, 2}, {NAN, 3}, {1, INFINITY}, {FLT_MAX / 2, FLT_MAX}};
    for (uint32_t i = 0; i < 7; i++)
    {
        desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
        desc.orbit_zoom_start = invalid[i][0];
        desc.orbit_zoom_end = invalid[i][1];
        AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&desc) == NULL);
    }
    desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
    desc.orbit_zoom_start = 0;
    desc.orbit_zoom_end = 0;
    DvzArcball* defaults = dvz_arcball_create(&desc);
    ANN(defaults);
    dvz_arcball_destroy(defaults);
    desc.orbit_zoom_start = 1.2f;
    desc.orbit_zoom_end = 4;
    DvzArcball* custom = dvz_arcball_create(&desc);
    ANN(custom);
    dvz_arcball_destroy(custom);
    return 0;
}



/**
 * A pan link transfers framing without changing a plain target's anatomical orbit policy.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_adaptive_pan_link_keeps_target_policy(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
    DvzController* source = dvz_arcball(scene, &desc);
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN;
    DvzController* target = dvz_arcball(scene, &desc);
    ANN(source);
    ANN(target);
    DvzArcball* source_arc = dvz_controller_arcball(source);
    DvzArcball* target_arc = dvz_controller_arcball(target);
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    _dvz_arcball_camera(source_arc, view, projection);
    _dvz_arcball_camera(target_arc, view, projection);
    AT(dvz_arcball_pan(source_arc, (vec2){0.8f, -0.4f}) == DVZ_OK);
    AT(dvz_arcball_zoom(source_arc, expf(2)) == DVZ_OK);
    DvzPointerEvent event = {
        .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_LEFT,
        .pos = {400, 300},
    };
    AT(dvz_arcball_pointer(source_arc, &event));
    event.type = DVZ_POINTER_EVENT_DRAG;
    glm_vec2_copy(event.pos, event.content.d.press_pos);
    glm_vec2_copy((vec2){500, 260}, event.pos);
    event.content.d.is_press_valid = true;
    AT(dvz_arcball_pointer(source_arc, &event));
    event.type = DVZ_POINTER_EVENT_DRAG_STOP;
    AT(dvz_arcball_pointer(source_arc, &event));
    DvzMVP source_before = {0};
    _test_arcball_snapshot(source_arc, view, projection, &source_before);
    AT(fabsf(source_before.view[3][0]) + fabsf(source_before.view[3][1]) > 1e-3f);
    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_PAN, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    _dvz_scene_controller_links_propagate(scene);
    DvzMVP source_after = {0}, target_before = {0};
    _test_arcball_snapshot(source_arc, view, projection, &source_after);
    _test_arcball_snapshot(target_arc, view, projection, &target_before);
    AT(_test_mat4_close(source_before.model, source_after.model, 1e-6f));
    AT(_test_mat4_close(source_before.view, source_after.view, 1e-6f));
    AT(_test_mat4_close(source_before.proj, source_after.proj, 1e-6f));
    vec3 origin_before = {0}, origin_after = {0};
    _test_arcball_project_ndc(&target_before, (vec4){0, 0, 0, 1}, origin_before);
    event.type = DVZ_POINTER_EVENT_DRAG_START;
    glm_vec2_copy((vec2){430, 280}, event.pos);
    AT(dvz_arcball_pointer(target_arc, &event));
    DvzMVP target_started = {0};
    _test_arcball_snapshot(target_arc, view, projection, &target_started);
    AT(_test_mat4_close(target_before.view, target_started.view, 1e-6f));
    event.type = DVZ_POINTER_EVENT_DRAG;
    glm_vec2_copy(event.pos, event.content.d.press_pos);
    glm_vec2_copy((vec2){510, 240}, event.pos);
    AT(dvz_arcball_pointer(target_arc, &event));
    DvzMVP target_after = {0};
    _test_arcball_snapshot(target_arc, view, projection, &target_after);
    AT(!_test_mat4_close(target_before.model, target_after.model, 1e-3f));
    _test_arcball_project_ndc(&target_after, (vec4){0, 0, 0, 1}, origin_after);
    for (uint32_t axis = 0; axis < 3; axis++)
        AC(origin_before[axis], origin_after[axis], 2e-5f);
    AT(_test_mat4_close(target_before.view, target_after.view, 2e-5f));
    _test_arcball_snapshot(source_arc, view, projection, &source_after);
    AT(_test_mat4_close(source_before.model, source_after.model, 1e-6f));
    AT(_test_mat4_close(source_before.view, source_after.view, 1e-6f));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * A pan update during simultaneous input preserves the target's already-frozen adaptive pivot.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_adaptive_pan_link_preserves_active_pivot(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
    DvzController* source = dvz_arcball(scene, &desc);
    DvzController* target = dvz_arcball(scene, &desc);
    ANN(source);
    ANN(target);
    DvzArcball* source_arc = dvz_controller_arcball(source);
    DvzArcball* target_arc = dvz_controller_arcball(target);
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    _dvz_arcball_camera(source_arc, view, projection);
    _dvz_arcball_camera(target_arc, view, projection);
    AT(dvz_arcball_pan(source_arc, (vec2){-0.6f, 0.3f}) == DVZ_OK);
    AT(dvz_arcball_pan(target_arc, (vec2){0.8f, -0.4f}) == DVZ_OK);
    AT(dvz_arcball_zoom(source_arc, expf(2)) == DVZ_OK);
    AT(dvz_arcball_zoom(target_arc, expf(2)) == DVZ_OK);
    DvzMVP target_initial = {0};
    _test_arcball_snapshot(target_arc, view, projection, &target_initial);
    const float eye_z = target_initial.view[3][2];
    // At full adaptation the target pivot is its original viewport center at anatomical depth.
    vec4 frozen_eye = {-target_initial.proj[2][0] * eye_z / target_initial.proj[0][0],
                       -target_initial.proj[2][1] * eye_z / target_initial.proj[1][1], eye_z, 1};
    DvzPointerEvent event = {
        .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_LEFT,
        .pos = {400, 300},
    };
    AT(dvz_arcball_pointer(target_arc, &event));
    AT(dvz_arcball_pointer(source_arc, &event));
    event.type = DVZ_POINTER_EVENT_DRAG;
    glm_vec2_copy(event.pos, event.content.d.press_pos);
    glm_vec2_copy((vec2){490, 270}, event.pos);
    event.content.d.is_press_valid = true;
    AT(dvz_arcball_pointer(target_arc, &event));
    glm_vec2_copy((vec2){440, 350}, event.pos);
    AT(dvz_arcball_pointer(source_arc, &event));
    AT(dvz_arcball_is_interacting(source_arc) && dvz_arcball_is_interacting(target_arc));
    DvzMVP before_link = {0};
    _test_arcball_snapshot(target_arc, view, projection, &before_link);
    DvzControllerLink* link = dvz_controller_link(
        scene, source, target, DVZ_CONTROLLER_LINK_PAN, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(link);
    _dvz_scene_controller_links_propagate(scene);
    DvzMVP linked = {0};
    _test_arcball_snapshot(target_arc, view, projection, &linked);
    AT(!_test_mat4_close(before_link.view, linked.view, 1e-3f));
    DvzArcballState state = {0};
    AT(dvz_arcball_state(target_arc, &state));
    AC(state.pan[0], -0.6f, 1e-6f);
    AC(state.pan[1], 0.3f, 1e-6f);
    mat4 eye_from_object = GLM_MAT4_IDENTITY_INIT;
    mat4 inverse = GLM_MAT4_IDENTITY_INIT;
    glm_mat4_mul(linked.view, linked.model, eye_from_object);
    glm_mat4_inv(eye_from_object, inverse);
    vec4 anchor = {0};
    glm_mat4_mulv(inverse, frozen_eye, anchor);
    vec3 fixed_before = {0}, fixed_after = {0};
    _test_arcball_project_ndc(&linked, anchor, fixed_before);
    glm_vec2_copy((vec2){530, 230}, event.pos);
    AT(dvz_arcball_pointer(target_arc, &event));
    DvzMVP continued = {0};
    _test_arcball_snapshot(target_arc, view, projection, &continued);
    AT(!_test_mat4_close(linked.model, continued.model, 1e-3f));
    _test_arcball_project_ndc(&continued, anchor, fixed_after);
    for (uint32_t axis = 0; axis < 3; axis++)
        AC(fixed_before[axis], fixed_after[axis], 2e-4f);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Tiny framing offsets converge continuously to unpanned rotation beyond the anatomical pivot.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_adaptive_orbit_small_pan_continuity(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    const float pans[] = {0, 0.01f, 0.001f, 0.0001f};
    DvzMVP unpanned = {0};
    float previous_difference = 0;
    for (uint32_t sample = 0; sample < 4; sample++)
    {
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
        DvzArcball* arc = dvz_arcball_create(&desc);
        ANN(arc);
        _dvz_arcball_camera(arc, view, projection);
        AT(dvz_arcball_zoom(arc, expf(3.1f)) == DVZ_OK);
        AT(dvz_arcball_pan(arc, (vec2){pans[sample], 0}) == DVZ_OK);
        DvzMVP before = {0}, started = {0}, after = {0};
        _test_arcball_snapshot(arc, view, projection, &before);
        DvzPointerEvent event = {
            .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_LEFT,
            .pos = {400, 300},
        };
        AT(dvz_arcball_pointer(arc, &event));
        _test_arcball_snapshot(arc, view, projection, &started);
        AT(_test_mat4_close(before.model, started.model, 1e-6f));
        AT(_test_mat4_close(before.view, started.view, 1e-6f));
        AT(_test_mat4_close(before.proj, started.proj, 1e-6f));
        event.type = DVZ_POINTER_EVENT_DRAG;
        glm_vec2_copy(event.pos, event.content.d.press_pos);
        glm_vec2_copy((vec2){500, 260}, event.pos);
        event.content.d.is_press_valid = true;
        AT(dvz_arcball_pointer(arc, &event));
        _test_arcball_snapshot(arc, view, projection, &after);
        if (sample == 0)
            unpanned = after;
        else
        {
            AT(_test_mat4_close(unpanned.model, after.model, 1e-6f));
            vec3 translation_difference = {0};
            for (uint32_t axis = 0; axis < 3; axis++)
                translation_difference[axis] = after.view[3][axis] - unpanned.view[3][axis];
            float difference = glm_vec3_norm(translation_difference);
            AT(isfinite(difference));
            if (sample == 1)
            {
                AT(difference > 1e-4f);
            }
            else
            {
                AT(difference < previous_difference * 0.1f + 1e-7f);
            }
            previous_difference = difference;
            if (sample == 3)
                AT(difference < 1e-5f);
        }
        dvz_arcball_destroy(arc);
    }
    return 0;
}



/**
 * Apply a complete right-drag using cumulative pixel shifts.
 *
 * @param arc arcball
 * @param dx horizontal pixel shift
 * @param dy vertical pixel shift
 * @return whether all gesture events were consumed
 */
static bool _test_arcball_drag_pan(DvzArcball* arc, float dx, float dy)
{
    DvzPointerEvent event = {
        .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_RIGHT,
        .pos = {400, 300},
    };
    if (!dvz_arcball_pointer(arc, &event))
        return false;
    event.type = DVZ_POINTER_EVENT_DRAG;
    glm_vec2_copy(event.pos, event.content.d.press_pos);
    glm_vec2_copy((vec2){dx, dy}, event.content.d.shift);
    glm_vec2_add(event.content.d.press_pos, event.content.d.shift, event.pos);
    event.content.d.is_press_valid = true;
    if (!dvz_arcball_pointer(arc, &event))
        return false;
    event.type = DVZ_POINTER_EVENT_DRAG_STOP;
    return dvz_arcball_pointer(arc, &event);
}



/**
 * Repeated projection pan/zoom remains an invertible two-dimensional image similarity.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_projection_zoom_has_no_camera_history(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_PROJECTION_ZOOM |
                            DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
    DvzArcball* arc = dvz_arcball_create(&desc);
    ANN(arc);
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    _dvz_arcball_camera(arc, view, projection);
    AT(dvz_arcball_initial(arc, (vec3){0.2f, -0.3f, 0.1f}) == DVZ_OK);
    DvzMVP initial = {0};
    _test_arcball_snapshot(arc, view, projection, &initial);
    vec4 landmarks[] = {{0, 0, 0.5f, 1}, {0.2f, -0.1f, -0.5f, 1}, {-0.1f, 0.2f, -1.5f, 1}};
    vec3 expected[3] = {{0}}, baseline[3] = {{0}};
    for (uint32_t point = 0; point < 3; point++)
    {
        _test_arcball_project_ndc(&initial, landmarks[point], expected[point]);
        glm_vec3_copy(expected[point], baseline[point]);
    }
    for (uint32_t cycle = 0; cycle < 120; cycle++)
    {
        float dx = ((int32_t)(cycle % 7) - 3) * 11.0f;
        float dy = ((int32_t)(cycle % 5) - 2) * 9.0f;
        float direction = cycle % 2 ? 2.0f : -2.0f;
        float wheel_ratio = 1;
        for (uint32_t operation = 0; operation < 4; operation++)
        {
            if (operation == 0 || operation == 2)
            {
                float factor = operation == 0 ? 1.0f : -wheel_ratio;
                AT(_test_arcball_drag_pan(arc, factor * dx, factor * dy));
                for (uint32_t point = 0; point < 3; point++)
                {
                    expected[point][0] += factor * dx / 400;
                    expected[point][1] -= factor * dy / 300;
                }
            }
            else
            {
                DvzMVP before = {0};
                _test_arcball_snapshot(arc, view, projection, &before);
                mat4 combined = GLM_MAT4_IDENTITY_INIT;
                mat4 inverse = GLM_MAT4_IDENTITY_INIT;
                glm_mat4_mul(before.view, before.model, combined);
                glm_mat4_mul(before.proj, combined, combined);
                glm_mat4_inv(combined, inverse);
                vec4 clip = {0}, center = {0};
                glm_mat4_mulv(before.proj, (vec4){0, 0, -2, 1}, clip);
                glm_mat4_mulv(inverse, (vec4){0, 0, clip[2] / clip[3], 1}, center);
                glm_vec4_scale(center, 1 / center[3], center);
                DvzArcballState old_state = {0}, new_state = {0};
                AT(dvz_arcball_state(arc, &old_state));
                DvzPointerEvent wheel = {
                    .type = DVZ_POINTER_EVENT_WHEEL,
                    .content.w.dir = {0, operation == 1 ? direction : -direction},
                };
                AT(dvz_arcball_pointer(arc, &wheel));
                AT(dvz_arcball_state(arc, &new_state));
                float ratio = new_state.zoom / old_state.zoom;
                if (operation == 1)
                    wheel_ratio = ratio;
                for (uint32_t point = 0; point < 3; point++)
                {
                    expected[point][0] *= ratio;
                    expected[point][1] *= ratio;
                }
                DvzMVP after = {0};
                _test_arcball_snapshot(arc, view, projection, &after);
                vec3 still_centered = {0};
                _test_arcball_project_ndc(&after, center, still_centered);
                AC(still_centered[0], 0, 3e-4f);
                AC(still_centered[1], 0, 3e-4f);
            }
            DvzMVP actual = {0};
            _test_arcball_snapshot(arc, view, projection, &actual);
            AT(_test_mat4_close(initial.view, actual.view, 1e-7f));
            AT(_test_mat4_close(initial.model, actual.model, 1e-7f));
            for (uint32_t point = 0; point < 3; point++)
            {
                vec3 ndc = {0};
                _test_arcball_project_ndc(&actual, landmarks[point], ndc);
                for (uint32_t axis = 0; axis < 3; axis++)
                    AC(ndc[axis], expected[point][axis], 2e-4f);
            }
        }
        // Each four-operation loop is algebraically closed, including camera-side hidden state.
        DvzMVP closed = {0};
        _test_arcball_snapshot(arc, view, projection, &closed);
        AT(_test_mat4_close(initial.view, closed.view, 1e-7f));
        AT(_test_mat4_close(initial.proj, closed.proj, 2e-4f));
        for (uint32_t point = 0; point < 3; point++)
        {
            vec3 ndc = {0};
            _test_arcball_project_ndc(&closed, landmarks[point], ndc);
            for (uint32_t axis = 0; axis < 3; axis++)
                AC(ndc[axis], baseline[point][axis], 2e-4f);
        }
    }
    AT(dvz_arcball_zoom(arc, 4) == DVZ_OK);
    AT(dvz_arcball_zoom(arc, 1) == DVZ_OK);
    DvzMVP scalar_roundtrip = {0};
    _test_arcball_snapshot(arc, view, projection, &scalar_roundtrip);
    AT(_test_mat4_close(initial.view, scalar_roundtrip.view, 1e-7f));
    AT(_test_mat4_close(initial.proj, scalar_roundtrip.proj, 2e-4f));
    // Hidden lateral history must not reappear when a later deep-zoom adaptive drag begins.
    DvzArcball* reference = dvz_arcball_create(&desc);
    ANN(reference);
    _dvz_arcball_camera(reference, view, projection);
    AT(dvz_arcball_initial(reference, (vec3){0.2f, -0.3f, 0.1f}) == DVZ_OK);
    AT(dvz_arcball_zoom(arc, 3) == DVZ_OK);
    AT(dvz_arcball_zoom(reference, 3) == DVZ_OK);
    DvzPointerEvent rotate = {
        .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_LEFT,
        .pos = {400, 300},
    };
    AT(dvz_arcball_pointer(arc, &rotate));
    AT(dvz_arcball_pointer(reference, &rotate));
    rotate.type = DVZ_POINTER_EVENT_DRAG;
    glm_vec2_copy(rotate.pos, rotate.content.d.press_pos);
    glm_vec2_copy((vec2){500, 260}, rotate.pos);
    rotate.content.d.is_press_valid = true;
    AT(dvz_arcball_pointer(arc, &rotate));
    AT(dvz_arcball_pointer(reference, &rotate));
    DvzMVP after_history = {0}, fresh = {0};
    _test_arcball_snapshot(arc, view, projection, &after_history);
    _test_arcball_snapshot(reference, view, projection, &fresh);
    AT(_test_mat4_close(after_history.model, fresh.model, 1e-6f));
    AT(_test_mat4_close(after_history.view, fresh.view, 1e-5f));
    AT(_test_mat4_close(after_history.proj, fresh.proj, 2e-4f));
    dvz_arcball_destroy(reference);
    AT(dvz_arcball_reset(arc) == DVZ_OK);
    DvzMVP reset = {0};
    _test_arcball_snapshot(arc, view, projection, &reset);
    AT(_test_mat4_close(initial.model, reset.model, 1e-7f));
    AT(_test_mat4_close(initial.view, reset.view, 1e-7f));
    AT(_test_mat4_close(initial.proj, reset.proj, 1e-7f));
    dvz_arcball_destroy(arc);
    return 0;
}



/**
 * Projection magnification adapts the physical orbit target without changing the camera distance.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_projection_zoom_adaptive_pivot(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    const float magnifications[] = {1, 3, 30};
    for (uint32_t sample = 0; sample < 3; sample++)
    {
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_PROJECTION_ZOOM |
                                DVZ_ARCBALL_FLAGS_ADAPTIVE_ORBIT;
        DvzArcball* arc = dvz_arcball_create(&desc);
        ANN(arc);
        _dvz_arcball_camera(arc, view, projection);
        DvzMVP initial = {0};
        _test_arcball_snapshot(arc, view, projection, &initial);
        AT(dvz_arcball_pan(arc, (vec2){0.4f, -0.2f}) == DVZ_OK);
        AT(dvz_arcball_zoom(arc, magnifications[sample]) == DVZ_OK);
        DvzMVP before = {0};
        _test_arcball_snapshot(arc, view, projection, &before);
        AT(_test_mat4_close(view, before.view, 1e-7f));
        const float eye_z = before.view[3][2];
        vec4 eye = {-before.proj[2][0] * eye_z / before.proj[0][0],
                    -before.proj[2][1] * eye_z / before.proj[1][1], eye_z, 1};
        mat4 inverse = GLM_MAT4_IDENTITY_INIT;
        glm_mat4_inv(before.view, inverse);
        vec4 anchor = {0, 0, 0, 1};
        if (sample)
            glm_mat4_mulv(inverse, eye, anchor);
        vec3 fixed_before = {0}, fixed_after = {0};
        _test_arcball_project_ndc(&before, anchor, fixed_before);
        DvzPointerEvent event = {
            .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_LEFT,
            .pos = {400, 300},
        };
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP started = {0};
        _test_arcball_snapshot(arc, view, projection, &started);
        AT(_test_mat4_close(before.model, started.model, 1e-7f));
        AT(_test_mat4_close(before.view, started.view, 1e-7f));
        AT(_test_mat4_close(before.proj, started.proj, 1e-7f));
        event.type = DVZ_POINTER_EVENT_DRAG;
        glm_vec2_copy(event.pos, event.content.d.press_pos);
        glm_vec2_copy((vec2){500, 260}, event.pos);
        event.content.d.is_press_valid = true;
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP after = {0};
        _test_arcball_snapshot(arc, view, projection, &after);
        AT(!_test_mat4_close(before.model, after.model, 1e-3f));
        _test_arcball_project_ndc(&after, anchor, fixed_after);
        for (uint32_t axis = 0; axis < 3; axis++)
            AC(fixed_before[axis], fixed_after[axis], 3e-4f);
        event.type = DVZ_POINTER_EVENT_DRAG_STOP;
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP stopped = {0};
        _test_arcball_snapshot(arc, view, projection, &stopped);
        AT(_test_mat4_close(after.model, stopped.model, 1e-7f));
        AT(_test_mat4_close(after.view, stopped.view, 1e-7f));
        AT(dvz_arcball_reset(arc) == DVZ_OK);
        DvzMVP reset = {0};
        _test_arcball_snapshot(arc, view, projection, &reset);
        AT(_test_mat4_close(initial.model, reset.model, 1e-7f));
        AT(_test_mat4_close(initial.view, reset.view, 1e-7f));
        AT(_test_mat4_close(initial.proj, reset.proj, 1e-7f));
        dvz_arcball_destroy(arc);
    }
    return 0;
}



/**
 * Reject incompatible magnification units while allowing compatible pose and orientation links.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_projection_zoom_validation_and_links(TstContext* suite, const TstCase* item)
{
    (void)item;
    DvzArcballDesc desc = dvz_arcball_desc();
    desc.controller_flags = DVZ_ARCBALL_FLAGS_PROJECTION_ZOOM;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&desc) == NULL);
    desc.controller_flags |= DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_VIEWPORT_ORBIT;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_arcball_create(&desc) == NULL);
    DvzScene* scene = dvz_scene();
    ANN(scene);
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_PROJECTION_ZOOM;
    DvzController* source = dvz_arcball(scene, &desc);
    DvzController* target = dvz_arcball(scene, &desc);
    desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN;
    DvzController* dolly = dvz_arcball(scene, &desc);
    ANN(source);
    ANN(target);
    ANN(dolly);
    const uint32_t incompatible[] = {
        DVZ_CONTROLLER_LINK_PAN, DVZ_CONTROLLER_LINK_ZOOM,
        DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM | DVZ_CONTROLLER_LINK_ROTATION,
    };
    for (uint32_t i = 0; i < 3; i++)
    {
        AT(dvz_controller_link(
               scene, source, dolly, incompatible[i], DVZ_CONTROLLER_LINK_ONE_WAY) == NULL);
        AT(dvz_controller_link(
               scene, dolly, source, incompatible[i], DVZ_CONTROLLER_LINK_TWO_WAY) == NULL);
    }
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    mat4 projection = GLM_MAT4_IDENTITY_INIT;
    glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
    glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
    DvzArcball* source_arc = dvz_controller_arcball(source);
    DvzArcball* target_arc = dvz_controller_arcball(target);
    _dvz_arcball_camera(source_arc, view, projection);
    _dvz_arcball_camera(target_arc, view, projection);
    AT(dvz_arcball_pan(source_arc, (vec2){0.3f, -0.2f}) == DVZ_OK);
    AT(dvz_arcball_zoom(source_arc, 2.5f) == DVZ_OK);
    AT(dvz_arcball_set(source_arc, (vec3){0.2f, -0.3f, 0.4f}) == DVZ_OK);
    DvzControllerLink* pose = dvz_controller_link(
        scene, source, target,
        DVZ_CONTROLLER_LINK_PAN | DVZ_CONTROLLER_LINK_ZOOM | DVZ_CONTROLLER_LINK_ROTATION,
        DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(pose);
    DvzControllerLink* rotation = dvz_controller_link(
        scene, source, dolly, DVZ_CONTROLLER_LINK_ROTATION, DVZ_CONTROLLER_LINK_ONE_WAY);
    ANN(rotation);
    _dvz_scene_controller_links_propagate(scene);
    DvzMVP source_mvp = {0}, target_mvp = {0};
    _test_arcball_snapshot(source_arc, view, projection, &source_mvp);
    _test_arcball_snapshot(target_arc, view, projection, &target_mvp);
    AT(_test_mat4_close(source_mvp.model, target_mvp.model, 1e-7f));
    AT(_test_mat4_close(source_mvp.view, target_mvp.view, 1e-7f));
    AT(_test_mat4_close(source_mvp.proj, target_mvp.proj, 1e-7f));
    mat4 dolly_model = GLM_MAT4_IDENTITY_INIT;
    dvz_arcball_model(dvz_controller_arcball(dolly), dolly_model);
    AT(_test_mat4_close(source_mvp.model, dolly_model, 1e-7f));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Wheel and linked magnification changes rebase the cumulative anchor of an ongoing pan.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_arcball_projection_zoom_during_pan_is_continuous(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    for (uint32_t linked = 0; linked < 2; linked++)
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzArcballDesc desc = dvz_arcball_desc();
        desc.controller_flags = DVZ_ARCBALL_FLAGS_SCREEN_PAN | DVZ_ARCBALL_FLAGS_PROJECTION_ZOOM;
        DvzController* target = dvz_arcball(scene, &desc);
        DvzController* source = dvz_arcball(scene, &desc);
        ANN(target);
        ANN(source);
        DvzArcball* arc = dvz_controller_arcball(target);
        DvzArcball* source_arc = dvz_controller_arcball(source);
        mat4 view = GLM_MAT4_IDENTITY_INIT;
        mat4 projection = GLM_MAT4_IDENTITY_INIT;
        glm_lookat((vec3){0, 0, 3}, (vec3){0, 0, 0}, (vec3){0, 1, 0}, view);
        glm_perspective(0.72f, 800.0f / 600, 0.01f, 100, projection);
        _dvz_arcball_camera(arc, view, projection);
        _dvz_arcball_camera(source_arc, view, projection);
        DvzPointerEvent event = {
            .type = DVZ_POINTER_EVENT_DRAG_START, .button = DVZ_POINTER_BUTTON_RIGHT,
            .pos = {400, 300},
        };
        AT(dvz_arcball_pointer(arc, &event));
        event.type = DVZ_POINTER_EVENT_DRAG;
        glm_vec2_copy((vec2){400, 300}, event.content.d.press_pos);
        glm_vec2_copy((vec2){40, -30}, event.content.d.shift);
        glm_vec2_copy((vec2){440, 270}, event.pos);
        event.content.d.is_press_valid = true;
        AT(dvz_arcball_pointer(arc, &event));
        DvzArcballState before = {0};
        AT(dvz_arcball_state(arc, &before));
        if (linked)
        {
            AT(dvz_arcball_zoom(source_arc, 2) == DVZ_OK);
            DvzPointerEvent press = {
                .type = DVZ_POINTER_EVENT_PRESS, .button = DVZ_POINTER_BUTTON_RIGHT};
            AT(dvz_arcball_pointer(source_arc, &press));
            DvzControllerLink* link = dvz_controller_link(
                scene, source, target, DVZ_CONTROLLER_LINK_ZOOM, DVZ_CONTROLLER_LINK_ONE_WAY);
            ANN(link);
            _dvz_scene_controller_links_propagate(scene);
        }
        else
        {
            DvzPointerEvent wheel = {
                .type = DVZ_POINTER_EVENT_WHEEL, .content.w.dir = {0, 2}};
            AT(dvz_arcball_pointer(arc, &wheel));
        }
        DvzArcballState zoomed_state = {0};
        AT(dvz_arcball_state(arc, &zoomed_state));
        AT(zoomed_state.zoom > before.zoom);
        AC(zoomed_state.pan[0], before.pan[0], 1e-6f);
        AC(zoomed_state.pan[1], before.pan[1], 1e-6f);
        DvzMVP zoomed = {0};
        _test_arcball_snapshot(arc, view, projection, &zoomed);
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP unchanged = {0};
        _test_arcball_snapshot(arc, view, projection, &unchanged);
        AT(_test_mat4_close(zoomed.model, unchanged.model, 1e-7f));
        AT(_test_mat4_close(zoomed.view, unchanged.view, 1e-7f));
        AT(_test_mat4_close(zoomed.proj, unchanged.proj, 1e-6f));
        event.content.d.shift[0] = 50;
        event.pos[0] = 450;
        AT(dvz_arcball_pointer(arc, &event));
        DvzMVP continued = {0};
        _test_arcball_snapshot(arc, view, projection, &continued);
        for (uint32_t point = 0; point < 3; point++)
        {
            vec4 position = {0.1f, -0.1f, 0.5f - point, 1};
            vec3 old_ndc = {0}, new_ndc = {0};
            _test_arcball_project_ndc(&zoomed, position, old_ndc);
            _test_arcball_project_ndc(&continued, position, new_ndc);
            AC(400 * (new_ndc[0] - old_ndc[0]), 10, 1e-3f);
            AC(300 * (new_ndc[1] - old_ndc[1]), 0, 1e-3f);
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Register scene panzoom and arcball tests.
 *
 * @param suite the active test suite
 * @return 0 on success
 */
int test_scene_panzoom_arcball(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene";

    TST_MODULE(suite, "scene");

    TST_GROUP("panzoom");
    TST_CASE(test_panzoom_create_reset);
    TST_CASE(test_panzoom_pan_shift);
    TST_CASE(test_panzoom_setters_update_drag_baseline);
    TST_CASE(test_panzoom_zoom_wheel);
    TST_CASE(test_panzoom_zoom_limits);
    TST_CASE(test_panzoom_keep_aspect_right_drag_diagonal_boundary);
    TST_CASE(test_panzoom_viewport_filters_pointer_events);
    TST_CASE(test_panzoom_double_click_resets);
    TST_CASE(test_panzoom_mvp_identity);
    TST_CASE(test_panel_panzoom_getter);
    TST_CASE(test_shared_panzoom_xy_visible_domains);
    TST_CASE(test_figure_window_to_layout_coordinates);
    TST_CASE(test_panzoom_panel_input_uses_hidpi_figure_coordinates);
    TST_CASE(test_panzoom_panel_input_uses_plot_viewport_with_reserve);
    TST_CASE(test_panzoom_panel_input_uses_event_window_size_without_resize);
    TST_CASE(test_split_panzoom_x_y_bindings);

    TST_GROUP("arcball");
    TST_CASE(test_arcball_create_reset);
    TST_CASE(test_arcball_rotate_produces_nonidentity_model);
    TST_CASE(test_arcball_end_commits_rotation);
    TST_CASE(test_arcball_rotate_axis_is_incremental);
    TST_CASE(test_arcball_camera_view_preserves_drag_anchor);
    TST_CASE(test_arcball_zoom_wheel);
    TST_CASE(test_arcball_pan_right_drag);
    TST_CASE(test_arcball_pan_tracks_pixels_at_camera_depth);
    TST_CASE(test_arcball_pan_depth_plane_tracks_surface);
    TST_CASE(test_arcball_screen_pan_tracks_pixels_at_all_depths);
    TST_CASE(test_arcball_screen_pan_rejects_viewport_orbit);
    TST_CASE(test_arcball_screen_pan_link_units);
    TST_CASE(test_arcball_screen_pan_zoom_follows_viewport_center);
    TST_CASE(test_arcball_default_zoom_preserves_view_plane);
    TST_CASE(test_arcball_screen_pan_zoom_link_offsets);
    TST_CASE(test_arcball_screen_pan_zoom_off_axis_projection);
    TST_CASE(test_arcball_adaptive_orbit_transition);
    TST_CASE(test_arcball_adaptive_orbit_depth_and_history);
    TST_CASE(test_arcball_adaptive_orbit_preserves_legacy_mapping);
    TST_CASE(test_arcball_adaptive_orbit_validation);
    TST_CASE(test_arcball_adaptive_pan_link_keeps_target_policy);
    TST_CASE(test_arcball_adaptive_pan_link_preserves_active_pivot);
    TST_CASE(test_arcball_adaptive_orbit_small_pan_continuity);
    TST_CASE(test_arcball_projection_zoom_has_no_camera_history);
    TST_CASE(test_arcball_projection_zoom_adaptive_pivot);
    TST_CASE(test_arcball_projection_zoom_validation_and_links);
    TST_CASE(test_arcball_projection_zoom_during_pan_is_continuous);
    TST_CASE(test_arcball_interaction_state);
    TST_CASE(test_arcball_double_click_resets);
    TST_CASE(test_arcball_rotation_after_large_pan);
    TST_CASE(test_arcball_pan_neutral_mapping_keeps_original_pivot);
    TST_CASE(test_arcball_rotation_gesture_stays_viewport_centered);
    TST_CASE(test_arcball_orbit_preserves_inspection_target);
    TST_CASE(test_arcball_orbit_freezes_camera_basis);
    TST_CASE(test_controller_link_arcball_live_orbit_pose);
    TST_CASE(test_controller_link_arcball_pan_keeps_active_rotation);
    TST_CASE(test_arcball_scene_binding_uses_panel_input);
    TST_CASE(test_arcball_panel_input_uses_hidpi_figure_coordinates);
    TST_CASE(test_arcball_linked_panel_wheel_targets_each_panel);
    TST_CASE(test_controller_link_arcball_rotation_only_keeps_target_centered);
    TST_CASE(test_controller_link_arcball_bidirectional_does_not_accumulate_drag);
    TST_CASE(test_orientation_gizmo_create_place_resize_and_visibility);
    TST_CASE(test_controller_link_panzoom_extent_x_only);
    TST_CASE(test_controller_link_panzoom_extent_x_equal_aspect_panels);
    TST_CASE(test_controller_link_panzoom_extent_x_bidirectional_does_not_accumulate_drag);
    TST_CASE(test_controller_link_panzoom_two_way_target_drives_source);
    TST_CASE(test_controller_link_panzoom_target_pointer_drives_linked_x_only);
    TST_CASE(test_controller_link_validation);
    TST_CASE(test_controller_link_destroy_stops_arcball_propagation);
    TST_CASE(test_controller_destroy_detaches_panels_links_and_reuses_slot);
    TST_CASE(test_controller_destroy_preserves_other_panel_bindings);

    TST_CASE(test_scene_arcball_only_mvp_composition);
    TST_CASE(test_scene_camera_arcball_mvp_composition);
    return 0;
}
