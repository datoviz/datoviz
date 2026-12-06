/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  RC4 scientific 3D tests: query freshness and stationary-pointer hover refresh               */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "datoviz/canvas.h"
#include "datoviz/geom.h"
#include "datoviz/input.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/scene.h"
#include "interaction/internal.h"
#include "scientific.h"
#include "testing.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define FRESH_SIZE 64u

/* Scene mutations that must invalidate an executed query result. */
typedef enum
{
    FRESH_MUTATE_CAMERA,
    FRESH_MUTATE_VISIBILITY,
    FRESH_MUTATE_GEOMETRY,
    FRESH_MUTATE_LINK_KEYS,
    FRESH_MUTATE_DESTROY,
    FRESH_MUTATE_COUNT,
} FreshMutation;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Create a query-capable triangle mesh covering the panel center.
 *
 * @param scene scene
 * @param z triangle depth
 * @return mesh visual
 */
static DvzVisual* _fresh_mesh(DvzScene* scene, float z)
{
    ANN(scene);
    DvzVisual* mesh = dvz_mesh(scene, 0);
    ANN(mesh);
    vec3 positions[3] = {{-.9f, -.9f, z}, {.9f, -.9f, z}, {0, .9f, z}};
    DvzColor colors[3] = {{255, 0, 0, 255}, {255, 0, 0, 255}, {255, 0, 0, 255}};
    int rc = dvz_visual_set_data(mesh, "position", positions, 3);
    ASSERT(rc == 0);
    rc = dvz_visual_set_data(mesh, "color", colors, 3);
    ASSERT(rc == 0);
    rc = dvz_visual_set_query_capabilities(mesh, DVZ_QUERY_CAPABILITY_ITEM);
    ASSERT(rc == 0);
    return mesh;
}



/**
 * Give a panel a perspective camera looking at the origin.
 *
 * @param panel panel
 * @return the panel camera, or NULL on failure
 */
static DvzCamera* _fresh_camera(DvzPanel* panel)
{
    ANN(panel);
    DvzCameraDesc desc = dvz_camera_desc();
    desc.view.eye[2] = 3.0f;
    desc.projection.fov_y = GLM_PI_4f;
    desc.projection.near_clip = 0.1f;
    desc.projection.far_clip = 100.0f;
    if (dvz_panel_set_camera_desc(panel, &desc) != DVZ_OK)
        return NULL;
    return dvz_panel_camera(panel);
}



/**
 * Build one item hit on a visual as returned by an executed query.
 *
 * @param scene scene owning the visual
 * @param visual hit visual
 * @param item item index
 * @param request_id request id
 * @return query result
 */
static DvzQueryResult
_fresh_hit(DvzScene* scene, DvzVisual* visual, uint32_t item, uint64_t request_id)
{
    ANN(scene);
    ANN(visual);
    DvzQueryResult query = {0};
    query.request_id = request_id;
    query.scene_id = dvz_scene_id(scene);
    query.visual_id = dvz_visual_id(visual);
    query.visual_family = DVZ_SCENE_VISUAL_FAMILY_MESH;
    query.status = DVZ_QUERY_STATUS_HIT;
    query.hit = true;
    query.resolved_target = DVZ_SCENE_TARGET_ITEM;
    query.resolved_id = item;
    query.item_id = item;
    return query;
}



/**
 * Build one panel-local pointer event.
 *
 * @param type event type
 * @param x panel x coordinate
 * @param y panel y coordinate
 * @param button button
 * @return pointer event
 */
static DvzPointerEvent
_fresh_pointer(DvzPointerEventType type, float x, float y, DvzPointerButton button)
{
    DvzPointerEvent event = {0};
    event.type = type;
    event.pos[0] = x;
    event.pos[1] = y;
    event.button = button;
    return event;
}



/**
 * Return the number of queued hover queries owned by an item interaction.
 *
 * @param scene scene
 * @param interaction item interaction
 * @return queued hover query count
 */
static uint32_t _fresh_hover_queued(const DvzScene* scene, const DvzItemInteraction* interaction)
{
    ANN(scene);
    uint32_t count = 0;
    for (uint32_t i = 0; i < scene->pending_query_count; i++)
    {
        const DvzPendingQueryRequest* pending = &scene->pending_queries[i];
        if (pending->item_interaction == interaction &&
            pending->item_interaction_kind == DVZ_ITEM_INTERACTION_QUERY_HOVER)
        {
            count++;
        }
    }
    return count;
}



/**
 * Resolve every queued query of an interaction with one result computed now.
 *
 * Emulates the synchronous native executor: the queue is drained, and the result is applied with
 * the stamp captured before "execution".
 *
 * @param scene scene
 * @param interaction item interaction
 * @param query result to apply to every drained hover query
 * @return number of drained hover queries
 */
static uint32_t
_fresh_resolve_hover(DvzScene* scene, DvzItemInteraction* interaction, const DvzQueryResult* query)
{
    ANN(scene);
    ANN(interaction);
    ANN(query);
    uint32_t count = _fresh_hover_queued(scene, interaction);
    DvzSceneQueryStamp stamp = {0};
    (void)_scene_query_stamp_capture(interaction->panel, &stamp);
    scene->pending_query_count = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        (void)_scene_item_interaction_apply_query_result_stamped(
            interaction, DVZ_ITEM_INTERACTION_QUERY_HOVER, query, &stamp);
    }
    return count;
}



/**
 * Apply one mutation that must invalidate previously executed results.
 *
 * @param scene scene
 * @param panel panel
 * @param mesh mutated mesh
 * @param channel link channel
 * @param kind mutation kind
 * @return 0 on success
 */
static int _fresh_mutate(
    DvzScene* scene, DvzPanel* panel, DvzVisual* mesh, DvzLinkChannel* channel, FreshMutation kind)
{
    ANN(scene);
    ANN(panel);
    ANN(mesh);
    ANN(channel);
    switch (kind)
    {
    case FRESH_MUTATE_CAMERA:
    {
        DvzCamera* camera = dvz_panel_camera(panel);
        AT(camera != NULL);
        DvzCameraView view = dvz_camera_view();
        view.eye[0] = 0.25f;
        view.eye[2] = 4.0f;
        AT(dvz_camera_set_view(camera, &view) == DVZ_OK);
        break;
    }
    case FRESH_MUTATE_VISIBILITY:
        AT(dvz_visual_set_visible(mesh, false) == DVZ_OK);
        break;
    case FRESH_MUTATE_GEOMETRY:
    {
        vec3 positions[3] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {0, .5f, 0}};
        AT(dvz_visual_set_data(mesh, "position", positions, 3) == 0);
        break;
    }
    case FRESH_MUTATE_LINK_KEYS:
    {
        uint64_t keys[3] = {(uint64_t)(int64_t)-315, UINT64_C(0x8000000000000000), 7};
        AT(dvz_visual_set_link_keys(mesh, channel, keys, 3) == DVZ_OK);
        break;
    }
    case FRESH_MUTATE_DESTROY:
        dvz_visual_destroy(mesh);
        break;
    default:
        return 1;
    }
    return 0;
}



/*************************************************************************************************/
/*  CPU tests                                                                                    */
/*************************************************************************************************/

/**
 * A result executed before a camera, visibility, geometry, link-key or destroy change is stale.
 *
 * The stale result must not change hover or selection when applied, and polling must report it
 * as DVZ_QUERY_STATUS_STALE_DROPPED without a hit identity.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_freshness_stale_results_rejected(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    for (uint32_t kind = 0; kind < FRESH_MUTATE_COUNT; kind++)
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, FRESH_SIZE, FRESH_SIZE, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        if (kind == FRESH_MUTATE_CAMERA)
        {
            DvzCamera* camera = _fresh_camera(panel);
            AT(camera != NULL);
        }
        DvzVisual* front = _fresh_mesh(scene, 0.0f);
        DvzVisual* back = _fresh_mesh(scene, 0.5f);
        AT(dvz_panel_add_visual(panel, back, NULL) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, front, NULL) == DVZ_OK);
        DvzLinkChannel* channel = dvz_link_channel(scene, "region");
        ANN(channel);
        DvzItemInteraction* pick = dvz_item_interaction(panel, NULL);
        ANN(pick);
        DvzHover* hover = dvz_item_interaction_hover(pick);
        DvzSelection* selection = dvz_item_interaction_selection(pick);
        ANN(hover);
        ANN(selection);

        // Current results apply, and hover/selection styling does not move the stamp.
        DvzSceneQueryStamp stamp = {0};
        AT(_scene_query_stamp_capture(panel, &stamp));
        AT(stamp.valid);
        DvzQueryResult hit_back = _fresh_hit(scene, back, 1, 0);
        AT(_scene_item_interaction_apply_query_result_stamped(
            pick, DVZ_ITEM_INTERACTION_QUERY_HOVER, &hit_back, &stamp));
        AT(hover->has_item);
        AT(hover->item.visual_id == dvz_visual_id(back));
        AT(_scene_query_stamp_current(panel, &stamp));
        AT(_scene_item_interaction_apply_query_result_stamped(
            pick, DVZ_ITEM_INTERACTION_QUERY_SELECTION, &hit_back, &stamp));
        AT(dvz_selection_count(selection) == 1);
        AT(_scene_query_stamp_current(panel, &stamp));

        const uint64_t front_id = dvz_visual_id(front);
        DvzQueryResult hit_front = _fresh_hit(scene, front, 2, 42);
        AT(_fresh_mutate(scene, panel, front, channel, (FreshMutation)kind) == 0);
        AT(!_scene_query_stamp_current(panel, &stamp));

        // The stale hover and selection results are dropped without styling.
        AT(!_scene_item_interaction_apply_query_result_stamped(
            pick, DVZ_ITEM_INTERACTION_QUERY_HOVER, &hit_front, &stamp));
        AT(hover->has_item);
        AT(hover->item.visual_id == dvz_visual_id(back));
        AT(pick->hover_needs_refresh);
        AT(!_scene_item_interaction_apply_query_result_stamped(
            pick, DVZ_ITEM_INTERACTION_QUERY_SELECTION, &hit_front, &stamp));
        AT(dvz_selection_count(selection) == 1);

        // Polling reports the stale result without a current hit.
        AT(_scene_query_push_result_stamped(scene, panel, 0, &stamp, &hit_front));
        DvzQueryResult polled = {0};
        AT(dvz_scene_poll_query(scene, &polled));
        AT(polled.status == DVZ_QUERY_STATUS_STALE_DROPPED);
        AT(!polled.hit);
        AT(polled.request_id == 42);
        AT(polled.visual_id == 0);
        AT(polled.visual_id != front_id);
        AT(polled.resolved_target == DVZ_SCENE_TARGET_NONE);
        AT(polled.link_key == 0);

        // A result stamped after the mutation is current again.
        DvzSceneQueryStamp fresh = {0};
        AT(_scene_query_stamp_capture(panel, &fresh));
        DvzQueryResult hit_now = _fresh_hit(scene, back, 0, 43);
        AT(_scene_query_push_result_stamped(scene, panel, 0, &fresh, &hit_now));
        AT(dvz_scene_poll_query(scene, &polled));
        AT(polled.status == DVZ_QUERY_STATUS_HIT);
        AT(polled.hit);
        AT(polled.visual_id == dvz_visual_id(back));

        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * A stationary pointer gets exactly one hover requery after a relevant settled mutation.
 *
 * Hover styling alone and unchanged state never requeue; selection persists across hover changes.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int
test_scientific_freshness_stationary_hover_requery(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, FRESH_SIZE, FRESH_SIZE, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzCamera* camera = _fresh_camera(panel);
    AT(camera != NULL);
    DvzVisual* mesh = _fresh_mesh(scene, 0.0f);
    DvzVisual* other = _fresh_mesh(scene, 0.5f);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, other, NULL) == DVZ_OK);
    DvzLinkChannel* channel = dvz_link_channel(scene, "region");
    ANN(channel);
    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(panel, router) == 0);
    DvzItemInteraction* pick = dvz_item_interaction(panel, NULL);
    ANN(pick);
    DvzHover* hover = dvz_item_interaction_hover(pick);
    DvzSelection* selection = dvz_item_interaction_selection(pick);

    // Initial hover from motion, then a persistent selection.
    DvzPointerEvent move = _fresh_pointer(DVZ_POINTER_EVENT_MOVE, 20, 24, DVZ_POINTER_BUTTON_NONE);
    dvz_input_emit_pointer(router, &move);
    AT(pick->hover_pointer_valid);
    DvzQueryResult hit = _fresh_hit(scene, mesh, 0, 0);
    AT(_fresh_resolve_hover(scene, pick, &hit) == 1);
    AT(hover->has_item);
    AT(dvz_selection_apply_query(selection, &hit) == DVZ_OK);
    AT(dvz_selection_count(selection) == 1);

    // Nothing changed, and hover styling itself (item_state writes) never requeues.
    AT(!_scene_item_interaction_refresh_hover(pick));
    AT(dvz_hover_clear(hover) == DVZ_OK);
    AT(dvz_hover_apply_query(hover, &hit) == DVZ_OK);
    AT(!_scene_item_interaction_refresh_hover(pick));
    AT(scene->pending_query_count == 0);

    // Each relevant mutation requeries exactly once at the last pointer position.
    for (uint32_t kind = 0; kind < FRESH_MUTATE_COUNT; kind++)
    {
        DvzVisual* target = kind == FRESH_MUTATE_DESTROY ? other : mesh;
        AT(_fresh_mutate(scene, panel, target, channel, (FreshMutation)kind) == 0);
        // Notified query-input changes requeue at mutation time; others requeue on the stamp
        // poll. Either way exactly one hover query is owed.
        (void)_scene_item_interaction_refresh_hover(pick);
        AT(_fresh_hover_queued(scene, pick) == 1);
        AC(scene->pending_queries[0].x, 20.0, 1e-9);
        AC(scene->pending_queries[0].y, 24.0, 1e-9);
        // At most once per mutation, even if processing happens later.
        AT(!_scene_item_interaction_refresh_hover(pick));
        AT(_fresh_hover_queued(scene, pick) == 1);
        DvzQueryResult result =
            kind % 2 == 0 ? hit
                          : (DvzQueryResult){
                                .scene_id = dvz_scene_id(scene), .status = DVZ_QUERY_STATUS_MISS};
        AT(_fresh_resolve_hover(scene, pick, &result) == 1);
        AT(hover->has_item == (kind % 2 == 0));
        AT(!_scene_item_interaction_refresh_hover(pick));
        AT(dvz_selection_count(selection) == 1);
        if (kind == FRESH_MUTATE_VISIBILITY)
        {
            // Restoring visibility is itself a relevant mutation.
            AT(dvz_visual_set_visible(mesh, true) == DVZ_OK);
            (void)_scene_item_interaction_refresh_hover(pick);
            AT(_fresh_hover_queued(scene, pick) == 1);
            AT(_fresh_resolve_hover(scene, pick, &hit) == 1);
        }
    }
    AT(hover->has_item);

    // A pointer outside the panel never requeries.
    DvzPointerEvent outside =
        _fresh_pointer(DVZ_POINTER_EVENT_MOVE, 400, 400, DVZ_POINTER_BUTTON_NONE);
    dvz_input_emit_pointer(router, &outside);
    AT(!pick->hover_pointer_valid);
    AT(dvz_visual_set_visible(mesh, false) == DVZ_OK);
    AT(!_scene_item_interaction_refresh_hover(pick));
    AT(scene->pending_query_count == 0);
    AT(dvz_visual_set_visible(mesh, true) == DVZ_OK);

    dvz_panel_connect_input(panel, NULL);
    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Press and drag suppress hover; the release schedules exactly one fresh hover query.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int
test_scientific_freshness_gesture_release_requery(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, FRESH_SIZE, FRESH_SIZE, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* mesh = _fresh_mesh(scene, 0.0f);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    DvzPointerGestureHandler* gestures = dvz_pointer_gesture_handler(router);
    ANN(gestures);
    AT(dvz_panel_connect_input(panel, router) == 0);
    DvzItemInteraction* pick = dvz_item_interaction(panel, NULL);
    ANN(pick);
    DvzHover* hover = dvz_item_interaction_hover(pick);
    DvzSelection* selection = dvz_item_interaction_selection(pick);

    DvzQueryResult hit = _fresh_hit(scene, mesh, 1, 0);
    DvzPointerEvent move = _fresh_pointer(DVZ_POINTER_EVENT_MOVE, 10, 12, DVZ_POINTER_BUTTON_NONE);
    dvz_input_emit_pointer(router, &move);
    AT(_fresh_resolve_hover(scene, pick, &hit) == 1);
    AT(hover->has_item);
    AT(dvz_selection_apply_query(selection, &hit) == DVZ_OK);

    // Press suspends hover; mutations during the gesture do not requery.
    DvzPointerEvent press =
        _fresh_pointer(DVZ_POINTER_EVENT_PRESS, 10, 12, DVZ_POINTER_BUTTON_LEFT);
    dvz_input_emit_pointer(router, &press);
    AT(pick->hover_suspended);
    AT(!hover->has_item);
    AT(_fresh_hover_queued(scene, pick) == 0);
    AT(dvz_visual_set_visible(mesh, false) == DVZ_OK);
    AT(!_scene_item_interaction_refresh_hover(pick));

    // Dragging keeps hover suppressed.
    move.pos[0] = 50;
    move.pos[1] = 54;
    dvz_input_emit_pointer(router, &move);
    AT(pick->hover_dragging);
    AT(_fresh_hover_queued(scene, pick) == 0);
    AT(dvz_visual_set_visible(mesh, true) == DVZ_OK);
    AT(!_scene_item_interaction_refresh_hover(pick));
    AT(_fresh_hover_queued(scene, pick) == 0);

    // Release inside the panel queues one hover query at the release position.
    DvzPointerEvent release =
        _fresh_pointer(DVZ_POINTER_EVENT_RELEASE, 50, 54, DVZ_POINTER_BUTTON_LEFT);
    dvz_input_emit_pointer(router, &release);
    AT(!pick->hover_dragging);
    AT(pick->hover_buttons == 0);
    AT(!pick->hover_suspended);
    AT(_fresh_hover_queued(scene, pick) == 1);
    uint32_t hover_index = 0;
    for (uint32_t i = 0; i < scene->pending_query_count; i++)
    {
        if (scene->pending_queries[i].item_interaction_kind == DVZ_ITEM_INTERACTION_QUERY_HOVER)
            hover_index = i;
    }
    AC(scene->pending_queries[hover_index].x, 50.0, 1e-9);
    AC(scene->pending_queries[hover_index].y, 54.0, 1e-9);
    AT(!_scene_item_interaction_refresh_hover(pick));
    AT(_fresh_resolve_hover(scene, pick, &hit) == 1);
    AT(hover->has_item);
    AT(!_scene_item_interaction_refresh_hover(pick));
    AT(dvz_selection_count(selection) == 1);

    // A press/release click without motion also restores hover once.
    dvz_input_emit_pointer(router, &press);
    AT(!hover->has_item);
    release.pos[0] = 10;
    release.pos[1] = 12;
    dvz_input_emit_pointer(router, &release);
    AT(_fresh_hover_queued(scene, pick) == 1);
    AT(_fresh_resolve_hover(scene, pick, &hit) == 1);
    AT(hover->has_item);
    AT(dvz_selection_count(selection) == 1);

    dvz_panel_connect_input(panel, NULL);
    dvz_pointer_gesture_handler_destroy(gestures);
    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}



/*************************************************************************************************/
/*  GPU tests                                                                                    */
/*************************************************************************************************/

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP

/**
 * A stationary pointer reveals a newly visible mesh through one real GPU hover query.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_freshness_stationary_reveal_gpu(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, FRESH_SIZE, FRESH_SIZE, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* mesh = _fresh_mesh(scene, 0.0f);
    AT(dvz_visual_set_visible(mesh, false) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
    DvzItemInteraction* pick = dvz_item_interaction(panel, NULL);
    ANN(pick);
    DvzHover* hover = dvz_item_interaction_hover(pick);
    DvzSelection* selection = dvz_item_interaction_selection(pick);

    DvzApp* app = _test_scientific_app(suite, scene);
    if (app == NULL)
    {
        dvz_scene_destroy(scene);
        return 0;
    }
    DvzView* view = dvz_view_offscreen(app, figure, FRESH_SIZE, FRESH_SIZE);
    ANN(view);
    // Route pointer events explicitly; the offscreen view has no window input.
    DvzInputRouter* router = dvz_input_router();
    ANN(router);
    AT(dvz_panel_connect_input(panel, router) == 0);

    // Hover over the hidden mesh: the real query misses.
    DvzPointerEvent move = _fresh_pointer(DVZ_POINTER_EVENT_MOVE, 32, 32, DVZ_POINTER_BUTTON_NONE);
    dvz_input_emit_pointer(router, &move);
    AT(_fresh_hover_queued(scene, pick) == 1);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(scene->pending_query_count == 0);
    AT(!hover->has_item);
    AT(pick->hover_stamp.valid);

    // Reveal the mesh without pointer motion: one frame requeries and hovers it.
    AT(dvz_visual_set_visible(mesh, true) == DVZ_OK);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(scene->pending_query_count == 0);
    AT(scene->query_executor.last_timing.completed_count == 1);
    AT(hover->has_item);
    AT(hover->item.visual_id == dvz_visual_id(mesh));

    // Unchanged frames, including the one redrawing hover styling, never requery.
    for (uint32_t frame = 0; frame < 3; frame++)
    {
        AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
        AT(scene->query_executor.last_timing.completed_count == 0);
        AT(scene->pending_query_count == 0);
        AT(hover->has_item);
    }

    // Selection persists when a stationary requery clears hover.
    DvzPointerEvent click =
        _fresh_pointer(DVZ_POINTER_EVENT_CLICK, 32, 32, DVZ_POINTER_BUTTON_LEFT);
    dvz_input_emit_pointer(router, &click);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(dvz_selection_count(selection) == 1);
    AT(dvz_visual_set_visible(mesh, false) == DVZ_OK);
    AT(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY);
    AT(scene->query_executor.last_timing.completed_count == 1);
    AT(!hover->has_item);
    AT(dvz_selection_count(selection) == 1);

    dvz_app_destroy(app);
    dvz_panel_connect_input(panel, NULL);
    dvz_input_router_destroy(router);
    dvz_scene_destroy(scene);
    return 0;
}

#endif



/**
 * Indexed-bank, fragment-clip and alpha-cutoff lifecycle changes invalidate executed results.
 *
 * Binding, unbinding or destroying a state bank, replacing fragment-clip coverage and changing
 * the alpha cutoff all move the stamp, so a result executed before them polls as stale. Bank word
 * updates are decoration and leave the stamp current.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scientific_freshness_lifecycle_invalidates(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    enum
    {
        BANK_BIND,
        BANK_UNBIND,
        BANK_DESTROY,
        BANK_WORDS,
        CLIP_SET,
        CUTOFF_SET,
        LIFECYCLE_COUNT,
    };
    for (uint32_t kind = 0; kind < LIFECYCLE_COUNT; kind++)
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, FRESH_SIZE, FRESH_SIZE, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        DvzVisual* mesh = dvz_mesh(scene, 0);
        ANN(mesh);
        DvzGeometry* geometry = dvz_geometry(3, 3);
        ANN(geometry);
        const double positions[3][3] = {{-.9, -.9, 0.0}, {.9, -.9, 0.0}, {0.0, .9, 0.0}};
        for (uint32_t i = 0; i < 3; i++)
        {
            memcpy(geometry->positions[i], positions[i], sizeof(positions[i]));
            geometry->normals[i][2] = 1.0;
            geometry->colors[i] = (DvzColor){255, 0, 0, 255};
            geometry->indices[i] = i;
        }
        AT(dvz_mesh_set_geometry(mesh, geometry) == DVZ_OK);
        dvz_geometry_destroy(geometry);
        AT(dvz_visual_set_query_capabilities(mesh, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);

        uint32_t words[2] = {DVZ_ITEM_STATE_NONE, DVZ_ITEM_STATE_NONE};
        DvzItemStateBufferDesc desc = dvz_item_state_buffer_desc();
        desc.slot_count = 2;
        desc.words = words;
        DvzItemStateBuffer* bank = dvz_item_state_buffer(scene, &desc);
        ANN(bank);
        uint32_t state_indices[3] = {0, 1, 0};
        if (kind != BANK_BIND)
            AT(dvz_visual_set_item_state_buffer(mesh, bank, state_indices, 3) == DVZ_OK);

        DvzItemInteraction* pick = dvz_item_interaction(panel, NULL);
        ANN(pick);
        DvzHover* hover = dvz_item_interaction_hover(pick);
        ANN(hover);
        DvzSceneQueryStamp stamp = {0};
        AT(_scene_query_stamp_capture(panel, &stamp));
        AT(stamp.valid);
        const uint64_t revision = figure->query_input_revision;
        bool expect_stale = true;
        switch (kind)
        {
        case BANK_BIND:
            AT(dvz_visual_set_item_state_buffer(mesh, bank, state_indices, 3) == DVZ_OK);
            break;
        case BANK_UNBIND:
            AT(dvz_visual_set_item_state_buffer(mesh, NULL, NULL, 0) == DVZ_OK);
            break;
        case BANK_DESTROY:
            dvz_item_state_buffer_destroy(bank);
            break;
        case BANK_WORDS:
        {
            const uint32_t slot = 1;
            const uint32_t word = DVZ_ITEM_STATE_SELECTED;
            AT(dvz_item_state_buffer_update(bank, &slot, &word, 1) == DVZ_OK);
            expect_stale = false;
            break;
        }
        case CLIP_SET:
        {
            vec2 clip[3] = {{1, 1}, {1, 1}, {1, 1}};
            AT(dvz_mesh_set_fragment_clip(mesh, (const vec2*)clip, 3) == DVZ_OK);
            break;
        }
        case CUTOFF_SET:
            AT(dvz_visual_set_alpha_cutoff(mesh, 0.25f) == DVZ_OK);
            break;
        default:
            break;
        }
        const bool stale = !_scene_query_stamp_current(panel, &stamp) ||
                           figure->query_input_revision != revision;
        if (stale != expect_stale)
            log_error("lifecycle freshness case %u: stale=%d expected=%d", kind, stale,
                      expect_stale);
        AT(stale == expect_stale);

        DvzQueryResult hit = _fresh_hit(scene, mesh, 0, 50 + kind);
        // A hover result executed before the change must not style the hover.
        AT(_scene_item_interaction_apply_query_result_stamped(
               pick, DVZ_ITEM_INTERACTION_QUERY_HOVER, &hit, &stamp) == !expect_stale);
        AT(hover->has_item == !expect_stale);
        AT(_scene_query_push_result_stamped(scene, panel, 0, &stamp, &hit));
        DvzQueryResult polled = {0};
        AT(dvz_scene_poll_query(scene, &polled));
        AT(polled.request_id == 50 + kind);
        AT(polled.status ==
           (expect_stale ? DVZ_QUERY_STATUS_STALE_DROPPED : DVZ_QUERY_STATUS_HIT));
        AT(polled.hit == !expect_stale);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/*************************************************************************************************/
/*  Registration                                                                                 */
/*************************************************************************************************/

void _test_scientific_freshness_register(TstSuite* suite, const char* tags)
{
    ANN(suite);
    TstCaseDesc desc = tst_case_desc(
        "scientific_freshness_stale_results_rejected",
        "test_scientific_freshness_stale_results_rejected",
        test_scientific_freshness_stale_results_rejected);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);

    desc = tst_case_desc(
        "scientific_freshness_lifecycle_invalidates",
        "test_scientific_freshness_lifecycle_invalidates",
        test_scientific_freshness_lifecycle_invalidates);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);

    desc = tst_case_desc(
        "scientific_freshness_stationary_hover_requery",
        "test_scientific_freshness_stationary_hover_requery",
        test_scientific_freshness_stationary_hover_requery);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);

    desc = tst_case_desc(
        "scientific_freshness_gesture_release_requery",
        "test_scientific_freshness_gesture_release_requery",
        test_scientific_freshness_gesture_release_requery);
    desc.tags = tags;
    tst_suite_add_case(suite, desc);

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
    _test_scientific_add_gpu_case(
        suite, "scientific_freshness_stationary_reveal_gpu",
        test_scientific_freshness_stationary_reveal_gpu, tags);
#endif
}
