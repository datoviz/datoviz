/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene turntable tests                                                                        */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <string.h>

#include "_assertions.h"
#include "_controllers.h"
#include "core/scene_notify_internal.h"
#include "_scene.h"
#include "controller_internal.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/scene.h"
#include "datoviz/scene/turntable.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

int test_turntable_create_default(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzTurntable* turntable = _dvz_turntable(NULL);
    ANN(turntable);
    AC(turntable->pivot[0], 0.0f, 1e-5f);
    AC(turntable->pivot[1], 0.0f, 1e-5f);
    AC(turntable->pivot[2], 0.0f, 1e-5f);
    AC(turntable->eye[0], 0.0f, 1e-5f);
    AC(turntable->eye[1], 0.0f, 1e-5f);
    AC(turntable->eye[2], 3.0f, 1e-5f);
    AC(turntable->distance, 3.0f, 1e-5f);
    dvz_turntable_destroy(turntable);
    return 0;
}



int test_turntable_orbit_preserves_distance(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzTurntable* turntable = _dvz_turntable(NULL);
    ANN(turntable);
    AT(dvz_turntable_orbit(turntable, GLM_PI_2f, 0.0f) == DVZ_OK);
    AT(dvz_turntable_orbit(NULL, GLM_PI_2f, 0.0f) == DVZ_ERROR);
    AC(turntable->distance, 3.0f, 1e-5f);
    AC(turntable->eye[0], -3.0f, 1e-5f);
    AC(turntable->eye[1], 0.0f, 1e-5f);
    AC(turntable->eye[2], 0.0f, 1e-4f);
    AT(turntable->pivot_marker_visible);
    dvz_turntable_destroy(turntable);
    return 0;
}



int test_turntable_z_up_orbit_uses_xy_plane(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzTurntableDesc desc = dvz_turntable_desc();
    desc.initial_view.eye[0] = -3.0f;
    desc.initial_view.eye[1] = 0.0f;
    desc.initial_view.eye[2] = 0.0f;
    desc.initial_view.target[0] = 0.0f;
    desc.initial_view.target[1] = 0.0f;
    desc.initial_view.target[2] = 0.0f;
    desc.initial_view.up[0] = 0.0f;
    desc.initial_view.up[1] = 0.0f;
    desc.initial_view.up[2] = 1.0f;
    DvzTurntable* turntable = _dvz_turntable(&desc);
    ANN(turntable);
    AC(turntable->eye[0], -3.0f, 1e-5f);
    AC(turntable->eye[1], 0.0f, 1e-5f);
    AC(turntable->eye[2], 0.0f, 1e-5f);

    AT(dvz_turntable_orbit(turntable, GLM_PI_2f, 0.0f) == DVZ_OK);
    AC(turntable->distance, 3.0f, 1e-5f);
    AC(turntable->eye[0], 0.0f, 1e-4f);
    AC(turntable->eye[1], 3.0f, 1e-5f);
    AC(turntable->eye[2], 0.0f, 1e-5f);

    dvz_turntable_destroy(turntable);
    return 0;
}



int test_turntable_pivot_preserves_eye(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzTurntable* turntable = _dvz_turntable(NULL);
    ANN(turntable);
    AT(dvz_turntable_pivot(turntable, (vec3){1.0f, 0.0f, 3.0f}) == DVZ_OK);
    AC(turntable->eye[0], 0.0f, 1e-5f);
    AC(turntable->eye[1], 0.0f, 1e-5f);
    AC(turntable->eye[2], 3.0f, 1e-5f);
    AC(turntable->distance, 1.0f, 1e-5f);
    AC(turntable->yaw, 0.0f, 1e-5f);
    AC(turntable->pitch, 0.0f, 1e-5f);
    dvz_turntable_destroy(turntable);
    return 0;
}



int test_turntable_pan_moves_pivot_and_eye(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzTurntable* turntable = _dvz_turntable(NULL);
    ANN(turntable);
    AT(dvz_turntable_pan(turntable, 1.0f, 2.0f) == DVZ_OK);
    AC(turntable->pivot[0], 1.0f, 1e-5f);
    AC(turntable->pivot[1], 2.0f, 1e-5f);
    AC(turntable->pivot[2], 0.0f, 1e-5f);
    AC(turntable->eye[0], 1.0f, 1e-5f);
    AC(turntable->eye[1], 2.0f, 1e-5f);
    AC(turntable->eye[2], 3.0f, 1e-5f);
    dvz_turntable_destroy(turntable);
    return 0;
}



int test_panel_turntable_getter(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    AT(panel->turntable == NULL);
    DvzController* controller = dvz_turntable(scene, NULL);
    ANN(controller);
    DvzTurntable* turntable = dvz_controller_turntable(controller);
    ANN(turntable);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == 0);
    AT(panel->turntable == turntable);
    AT(panel->camera != NULL);
    AT(turntable->camera == NULL);

    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);
    AC(mvp.view[3][2], -3.0f, 1e-4f);

    dvz_scene_destroy(scene);
    return 0;
}


int test_turntable_pitch_and_distance_clamps(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzTurntableDesc desc = dvz_turntable_desc();
    desc.min_pitch = -0.25f;
    desc.max_pitch = +0.25f;
    desc.min_distance = 2.0f;
    desc.max_distance = 4.0f;
    desc.controller_flags |= DVZ_TURNTABLE_FLAGS_CLAMP_DISTANCE;
    DvzTurntable* turntable = _dvz_turntable(&desc);
    ANN(turntable);

    AT(dvz_turntable_orbit(turntable, 0.0f, 10.0f) == DVZ_OK);
    AC(turntable->pitch, 0.25f, 1e-5f);
    AT(dvz_turntable_orbit(turntable, 0.0f, -10.0f) == DVZ_OK);
    AC(turntable->pitch, -0.25f, 1e-5f);

    AT(dvz_turntable_dolly(turntable, -10.0f) == DVZ_OK);
    AC(turntable->distance, 2.0f, 1e-5f);
    AT(dvz_turntable_dolly(turntable, +10.0f) == DVZ_OK);
    AC(turntable->distance, 4.0f, 1e-5f);

    dvz_turntable_destroy(turntable);
    return 0;
}



int test_turntable_double_click_resets(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzTurntable* turntable = _dvz_turntable(NULL);
    ANN(turntable);
    AT(dvz_turntable_orbit(turntable, 0.5f, 0.2f) == DVZ_OK);
    AT(dvz_turntable_dolly(turntable, -1.0f) == DVZ_OK);

    DvzPointerEvent ev = {.type = DVZ_POINTER_EVENT_DOUBLE_CLICK};
    AT(dvz_turntable_pointer(turntable, &ev));
    AC(turntable->distance, 3.0f, 1e-5f);
    AC(turntable->yaw, -GLM_PI_2f, 1e-5f);
    AC(turntable->pitch, 0.0f, 1e-5f);

    dvz_turntable_destroy(turntable);
    return 0;
}



int test_turntable_scene_binding_uses_panel_input(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    ANN(panel);

    DvzController* controller = dvz_turntable(scene, NULL);
    ANN(controller);
    DvzTurntable* turntable = dvz_controller_turntable(controller);
    ANN(turntable);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == 0);
    AT(panel->camera != NULL);
    AT(turntable->camera == NULL);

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
    AC(turntable->distance, 3.0f, 1e-5f);

    DvzInputEvent inside = outside;
    inside.content.pointer.pos[0] = 200.0f;
    dvz_input_emit_event(router, &inside);
    AT(turntable->distance < 3.0f);
    AT(turntable->camera == NULL);

    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);
    AT(mvp.view[3][2] < -2.0f);

    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Scene pose publication helpers                                                               */
/*************************************************************************************************/

/**
 * Read one panel's public 3D view state.
 *
 * @param panel the panel
 * @return the public view state
 */
static DvzPanelView3DState _turntable_view_state(DvzPanel* panel)
{
    DvzPanelView3DState state = {0};
    bool ok = dvz_panel_view3d_state(panel, &state);
    ASSERT(ok);
    (void)ok;
    return state;
}



/**
 * Return whether a vec3 matches expected components.
 *
 * @param v vector
 * @param x expected x
 * @param y expected y
 * @param z expected z
 * @param eps absolute tolerance
 * @return whether all components match
 */
static bool _turntable_vec3_eq(const vec3 v, float x, float y, float z, float eps)
{
    return fabsf(v[0] - x) <= eps && fabsf(v[1] - y) <= eps && fabsf(v[2] - z) <= eps;
}



/**
 * Return whether two public view states carry the same pose and view matrix.
 *
 * @param a first state
 * @param b second state
 * @return whether the poses agree
 */
static bool _turntable_views_agree(const DvzPanelView3DState* a, const DvzPanelView3DState* b)
{
    if (!_turntable_vec3_eq(a->view.eye, b->view.eye[0], b->view.eye[1], b->view.eye[2], 1e-5f))
        return false;
    if (!_turntable_vec3_eq(
            a->view.target, b->view.target[0], b->view.target[1], b->view.target[2], 1e-5f))
        return false;
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
            if (fabsf(a->view_matrix[c][r] - b->view_matrix[c][r]) > 1e-5f)
                return false;
    return true;
}



/**
 * Return whether a view matrix maps one world point to an expected view-space point.
 *
 * @param state public view state
 * @param world world-space point
 * @param expected expected view-space point
 * @return whether the mapping matches
 */
static bool _turntable_view_maps(const DvzPanelView3DState* state, vec3 world, vec3 expected)
{
    vec4 p = {world[0], world[1], world[2], 1.0f};
    vec4 out = {0};
    mat4 view = GLM_MAT4_IDENTITY_INIT;
    memcpy(view, state->view_matrix, sizeof(mat4));
    glm_mat4_mulv(view, p, out);
    return _turntable_vec3_eq(out, expected[0], expected[1], expected[2], 1e-4f) &&
           fabsf(out[3] - 1.0f) <= 1e-5f;
}



/*************************************************************************************************/
/*  Scene pose publication tests                                                                 */
/*************************************************************************************************/

int test_turntable_scene_orbit_updates_bound_panels(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 900, 300, 0);
    ANN(figure);
    DvzPanel* panel_a = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f / 3.0f, 1.0f});
    DvzPanel* panel_b = dvz_panel(figure, &(DvzPanelDesc){1.0f / 3.0f, 0.0f, 1.0f / 3.0f, 1.0f});
    DvzPanel* panel_c = dvz_panel(figure, &(DvzPanelDesc){2.0f / 3.0f, 0.0f, 1.0f / 3.0f, 1.0f});
    ANN(panel_a);
    ANN(panel_b);
    ANN(panel_c);

    DvzController* shared = dvz_turntable(scene, NULL);
    DvzController* other = dvz_turntable(scene, NULL);
    ANN(shared);
    ANN(other);
    DvzTurntable* turntable = dvz_controller_turntable(shared);
    ANN(turntable);
    AT(dvz_panel_bind_controller(panel_a, shared, DVZ_DIM_MASK_XYZ) == 0);
    AT(dvz_panel_bind_controller(panel_b, shared, DVZ_DIM_MASK_XYZ) == 0);
    AT(dvz_panel_bind_controller(panel_c, other, DVZ_DIM_MASK_XYZ) == 0);

    DvzPanelView3DState a0 = _turntable_view_state(panel_a);
    DvzPanelView3DState b0 = _turntable_view_state(panel_b);
    DvzPanelView3DState c0 = _turntable_view_state(panel_c);
    AT(_turntable_vec3_eq(a0.view.eye, 0.0f, 0.0f, 3.0f, 1e-5f));
    uint64_t frame0 = figure->frame_revision;
    uint64_t query0 = figure->query_input_revision;

    // Public payload orbit, as in the Python probe.
    AT(dvz_turntable_orbit(turntable, GLM_PI_2f, 0.0f) == DVZ_OK);

    DvzPanelView3DState a1 = _turntable_view_state(panel_a);
    DvzPanelView3DState b1 = _turntable_view_state(panel_b);
    DvzPanelView3DState c1 = _turntable_view_state(panel_c);

    // Pose: eye moves analytically to (-3, 0, 0) and still targets the pivot.
    AT(_turntable_vec3_eq(a1.view.eye, -3.0f, 0.0f, 0.0f, 1e-4f));
    AT(_turntable_vec3_eq(a1.view.target, 0.0f, 0.0f, 0.0f, 1e-5f));
    AT(_turntable_view_maps(&a1, (vec3){-3.0f, 0.0f, 0.0f}, (vec3){0.0f, 0.0f, 0.0f}));
    AT(_turntable_view_maps(&a1, (vec3){0.0f, 0.0f, 0.0f}, (vec3){0.0f, 0.0f, -3.0f}));
    AT(!_turntable_views_agree(&a0, &a1));

    // Both panels sharing the controller agree; projection is untouched.
    AT(_turntable_views_agree(&a1, &b1));
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++)
            AC(a1.projection_matrix[c][r], a0.projection_matrix[c][r], 1e-6f);

    // View/query revisions and frame demand advance.
    AT(a1.revision != a0.revision);
    AT(b1.revision != b0.revision);
    AT(figure->frame_revision != frame0);
    AT(figure->query_input_revision != query0);

    // The unrelated controller and panel keep their pose and revision.
    AT(_turntable_views_agree(&c0, &c1));
    AT(c1.revision == c0.revision);
    DvzTurntable* other_turntable = dvz_controller_turntable(other);
    ANN(other_turntable);
    AT(_turntable_vec3_eq(other_turntable->eye, 0.0f, 0.0f, 3.0f, 1e-5f));

    // No permanent camera binding of the shared payload to one panel.
    AT(turntable->camera == NULL);

    dvz_scene_destroy(scene);
    return 0;
}



int test_turntable_scene_pan_dolly_pivot_reset(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);
    DvzController* controller = dvz_turntable(scene, NULL);
    ANN(controller);
    DvzTurntable* turntable = dvz_controller_turntable(controller);
    ANN(turntable);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == 0);
    DvzPanelView3DState s0 = _turntable_view_state(panel);

    AT(dvz_turntable_dolly(turntable, -1.0f) == DVZ_OK);
    DvzPanelView3DState s1 = _turntable_view_state(panel);
    AT(_turntable_vec3_eq(s1.view.eye, 0.0f, 0.0f, 2.0f, 1e-4f));
    AT(s1.revision != s0.revision);

    AT(dvz_turntable_pan(turntable, 1.0f, 2.0f) == DVZ_OK);
    DvzPanelView3DState s2 = _turntable_view_state(panel);
    AT(_turntable_vec3_eq(s2.view.eye, 1.0f, 2.0f, 2.0f, 1e-4f));
    AT(_turntable_vec3_eq(s2.view.target, 1.0f, 2.0f, 0.0f, 1e-4f));
    AT(s2.revision != s1.revision);

    // Pivot change preserves the eye and retargets the camera.
    AT(dvz_turntable_pivot(turntable, (vec3){0.0f, 0.0f, 0.0f}) == DVZ_OK);
    DvzPanelView3DState s3 = _turntable_view_state(panel);
    AT(_turntable_vec3_eq(s3.view.eye, 1.0f, 2.0f, 2.0f, 1e-4f));
    AT(_turntable_vec3_eq(s3.view.target, 0.0f, 0.0f, 0.0f, 1e-4f));
    AT(s3.revision != s2.revision);

    AT(dvz_turntable_reset(turntable) == DVZ_OK);
    DvzPanelView3DState s4 = _turntable_view_state(panel);
    AT(_turntable_views_agree(&s4, &s0));
    AT(s4.revision != s3.revision);

    // Viewport changes are not pose changes.
    uint64_t frame_before = figure->frame_revision;
    AT(dvz_turntable_viewport(turntable, 0.0f, 0.0f, 100.0f, 100.0f) == DVZ_OK);
    AT(dvz_turntable_resize(turntable, 200.0f, 100.0f) == DVZ_OK);
    DvzPanelView3DState s5 = _turntable_view_state(panel);
    AT(s5.revision == s4.revision);
    AT(figure->frame_revision == frame_before);

    dvz_scene_destroy(scene);
    return 0;
}



int test_turntable_scene_input_orbit_publishes_once(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 400, 0);
    ANN(figure);
    DvzPanel* panel_a = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* panel_b = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(panel_a);
    ANN(panel_b);
    DvzController* controller = dvz_turntable(scene, NULL);
    ANN(controller);
    DvzTurntable* turntable = dvz_controller_turntable(controller);
    ANN(turntable);
    AT(dvz_panel_bind_controller(panel_a, controller, DVZ_DIM_MASK_XYZ) == 0);
    AT(dvz_panel_bind_controller(panel_b, controller, DVZ_DIM_MASK_XYZ) == 0);

    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(panel_a, router) == 0);

    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    _scene_panel_pixel_rect(panel_a, &x, &y, &w, &h);
    AT(w > 0.0f && h > 0.0f);
    float yaw0 = turntable->yaw;
    DvzPanelView3DState b0 = _turntable_view_state(panel_b);
    uint64_t frame0 = figure->frame_revision;

    float cx = x + 0.5f * w;
    float cy = y + 0.5f * h;
    float dx = 0.1f * w;
    DvzInputEvent drag = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer =
            {
                .type = DVZ_POINTER_EVENT_DRAG,
                .button = DVZ_POINTER_BUTTON_LEFT,
                .pos = {cx + dx, cy},
                .content.d =
                    {
                        .press_pos = {cx, cy},
                        .last_pos = {cx, cy},
                        .is_press_valid = true,
                    },
            },
    };
    dvz_input_emit_event(router, &drag);

    // One application of the drag: yaw advances by yaw_speed * dx / w * pi, not twice.
    AC(turntable->yaw, yaw0 + turntable->yaw_speed * dx / w * GLM_PIf, 1e-4f);
    DvzPanelView3DState a1 = _turntable_view_state(panel_a);
    DvzPanelView3DState b1 = _turntable_view_state(panel_b);
    AT(_turntable_views_agree(&a1, &b1));
    AT(b1.revision != b0.revision);
    AT(figure->frame_revision != frame0);
    AT(turntable->camera == NULL);

    // The observer is active again after dispatch: a programmatic orbit reaches panel B.
    AT(dvz_turntable_orbit(turntable, 0.25f, 0.0f) == DVZ_OK);
    DvzPanelView3DState b2 = _turntable_view_state(panel_b);
    AT(!_turntable_views_agree(&b1, &b2));
    AT(b2.revision != b1.revision);

    // Double-click reset through input restores the initial pose on both panels.
    DvzInputEvent dbl = {
        .type = DVZ_INPUT_EVENT_POINTER,
        .content.pointer = {.type = DVZ_POINTER_EVENT_DOUBLE_CLICK, .pos = {cx, cy}},
    };
    dvz_input_emit_event(router, &dbl);
    AC(turntable->yaw, yaw0, 1e-5f);
    DvzPanelView3DState b3 = _turntable_view_state(panel_b);
    AT(_turntable_views_agree(&b3, &b0));

    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}



int test_turntable_scene_destroy_rebind_safe(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 800, 600, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    ANN(panel);

    DvzController* first = dvz_turntable(scene, NULL);
    DvzController* second = dvz_turntable(scene, NULL);
    ANN(first);
    ANN(second);
    DvzTurntable* first_payload = dvz_controller_turntable(first);
    DvzTurntable* second_payload = dvz_controller_turntable(second);
    ANN(first_payload);
    ANN(second_payload);

    // Rebinding replaces the old controller; its pose changes no longer reach the panel.
    AT(dvz_panel_bind_controller(panel, first, DVZ_DIM_MASK_XYZ) == 0);
    AT(dvz_panel_bind_controller(panel, second, DVZ_DIM_MASK_XYZ) == 0);
    DvzPanelView3DState s0 = _turntable_view_state(panel);
    AT(dvz_turntable_orbit(first_payload, GLM_PI_2f, 0.0f) == DVZ_OK);
    DvzPanelView3DState s1 = _turntable_view_state(panel);
    AT(_turntable_views_agree(&s0, &s1));
    AT(s1.revision == s0.revision);

    // Unbound orbit still succeeds and keeps the low-level pose.
    AT(_turntable_vec3_eq(first_payload->eye, -3.0f, 0.0f, 0.0f, 1e-4f));

    // Destroy the bound controller, then reuse its slot for a new controller.
    dvz_controller_destroy(second);
    AT(dvz_panel_controller(panel, DVZ_DIM_X) == NULL);
    DvzController* third = dvz_turntable(scene, NULL);
    ANN(third);
    DvzTurntable* third_payload = dvz_controller_turntable(third);
    ANN(third_payload);
    AT(dvz_turntable_orbit(third_payload, GLM_PI_2f, 0.0f) == DVZ_OK);
    DvzPanelView3DState s2 = _turntable_view_state(panel);
    AT(_turntable_views_agree(&s1, &s2));

    // Binding installs the current pose, and later mutations publish to the new binding.
    AT(dvz_panel_bind_controller(panel, third, DVZ_DIM_MASK_XYZ) == 0);
    DvzPanelView3DState s3 = _turntable_view_state(panel);
    AT(_turntable_vec3_eq(s3.view.eye, -3.0f, 0.0f, 0.0f, 1e-4f));
    AT(dvz_turntable_orbit(third_payload, -GLM_PI_2f, 0.0f) == DVZ_OK);
    DvzPanelView3DState s4 = _turntable_view_state(panel);
    AT(_turntable_vec3_eq(s4.view.eye, 0.0f, 0.0f, 3.0f, 1e-4f));
    AT(s4.revision != s3.revision);

    dvz_scene_destroy(scene);
    return 0;
}



int test_turntable_explicit_camera_contract(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    // Standalone payload without a camera: apply keeps its error contract, mutators succeed.
    DvzTurntable* turntable = _dvz_turntable(NULL);
    ANN(turntable);
    AT(dvz_turntable_apply_camera(turntable) == DVZ_ERROR);
    AT(dvz_turntable_orbit(turntable, GLM_PI_2f, 0.0f) == DVZ_OK);

    // Explicit camera: mutations update it directly, with no scene owner involved.
    DvzCameraDesc camera_desc = dvz_camera_desc();
    DvzCamera* camera = dvz_camera_create(&camera_desc);
    ANN(camera);
    AT(dvz_turntable_set_camera(turntable, camera) == DVZ_OK);
    DvzCameraView view = {0};
    dvz_camera_get_view(camera, &view);
    AT(_turntable_vec3_eq(view.eye, -3.0f, 0.0f, 0.0f, 1e-4f));
    AT(dvz_turntable_reset(turntable) == DVZ_OK);
    dvz_camera_get_view(camera, &view);
    AT(_turntable_vec3_eq(view.eye, 0.0f, 0.0f, 3.0f, 1e-4f));
    AT(dvz_turntable_apply_camera(turntable) == DVZ_OK);

    dvz_turntable_destroy(turntable);
    dvz_camera_destroy(camera);
    return 0;
}



typedef struct
{
    DvzTurntable* turntable;
    bool entered;
    DvzResult result;
} TurntableNestedPose;

/**
 * Apply one additional public pose mutation from a host frame request.
 * @param figure requesting figure
 * @param user_data bounded nested-mutation state
 */
static void _turntable_nested_pose(DvzFigure* figure, void* user_data)
{
    (void)figure;
    TurntableNestedPose* state = (TurntableNestedPose*)user_data;
    if (state->entered)
        return;
    state->entered = true;
    state->result = dvz_turntable_orbit(state->turntable, GLM_PI_4f, 0.0f);
}

/**
 * Preserve the most recent pose in every bound panel when a host callback mutates it again.
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
int test_turntable_scene_nested_pose_publication(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 640, 480, 0);
    ANN(figure);
    DvzPanel* first = dvz_panel(figure, &(DvzPanelDesc){0, 0, .5f, 1});
    DvzPanel* second = dvz_panel(figure, &(DvzPanelDesc){.5f, 0, .5f, 1});
    ANN(first);
    ANN(second);
    DvzController* controller = dvz_turntable(scene, NULL);
    ANN(controller);
    AT(dvz_panel_bind_controller(first, controller, DVZ_DIM_MASK_XYZ) == DVZ_OK);
    AT(dvz_panel_bind_controller(second, controller, DVZ_DIM_MASK_XYZ) == DVZ_OK);
    TurntableNestedPose state = {.turntable = dvz_controller_turntable(controller)};
    AT(_scene_add_request_frame_callback(scene, _turntable_nested_pose, &state));
    AT(dvz_turntable_orbit(state.turntable, GLM_PI_4f, 0.0f) == DVZ_OK);
    _scene_remove_request_frame_callback(scene, _turntable_nested_pose, &state);
    AT(state.entered && state.result == DVZ_OK);
    DvzPanelView3DState first_view = _turntable_view_state(first);
    DvzPanelView3DState second_view = _turntable_view_state(second);
    AT(_turntable_vec3_eq(first_view.view.eye, -3, 0, 0, 1e-4f));
    AT(_turntable_views_agree(&first_view, &second_view));
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  Test suite                                                                                   */
/*************************************************************************************************/

int test_scene_turntable(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene,turntable";
    TST_MODULE(suite, "scene");
    TST_GROUP("turntable");
    TST_CASE(test_turntable_create_default);
    TST_CASE(test_turntable_orbit_preserves_distance);
    TST_CASE(test_turntable_z_up_orbit_uses_xy_plane);
    TST_CASE(test_turntable_pivot_preserves_eye);
    TST_CASE(test_turntable_pan_moves_pivot_and_eye);
    TST_CASE(test_panel_turntable_getter);
    TST_CASE(test_turntable_pitch_and_distance_clamps);
    TST_CASE(test_turntable_double_click_resets);
    TST_CASE(test_turntable_scene_binding_uses_panel_input);
    TST_CASE(test_turntable_scene_orbit_updates_bound_panels);
    TST_CASE(test_turntable_scene_pan_dolly_pivot_reset);
    TST_CASE(test_turntable_scene_input_orbit_publishes_once);
    TST_CASE(test_turntable_scene_destroy_rebind_safe);
    TST_CASE(test_turntable_explicit_camera_contract);
    TST_CASE(test_turntable_scene_nested_pose_publication);
    return 0;
}
