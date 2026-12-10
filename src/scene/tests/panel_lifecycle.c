/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_alloc.h"
#include "_assertions.h"
#include "_scene.h"
#include "datoviz/scene.h"
#include "interaction/internal.h"
#include "query/internal.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Check the constructor defaults of a reused panel, including previously dormant state.
 *
 * @param panel newly created panel
 * @param figure owning figure
 * @return zero on success
 */
static int _panel_lifecycle_defaults(const DvzPanel* panel, const DvzFigure* figure)
{
    AT(panel->figure == figure);
    AT(panel->visual_count == 0);
    AT(panel->visuals[0].visual == NULL);
    AT(panel->grid == NULL && panel->composition_ns == 0);
    AT(panel->input_router == NULL && panel->input_subscription_id == 0);
    AT(panel->panzoom == NULL && panel->arcball == NULL && panel->camera == NULL);
    AT(panel->fly == NULL && panel->turntable == NULL);
    AT(panel->fly_pivot_marker_visual == NULL);
    AT(panel->volume_occluder_visual == NULL);
    AT(!panel->volume_occlusion_enabled && !panel->scene_occlusion_enabled);
    AT(!panel->view2d_enabled && !panel->view2d_domain_x_set && !panel->view2d_domain_y_set);
    AT(panel->view2d_domain_x.min == -1 && panel->view2d_domain_x.max == 1);
    AT(panel->view2d_revision == 1 && panel->view3d_revision == 1);
    AT(panel->active_view_kind == DVZ_PANEL_VIEW_KIND_NONE);
    AT(panel->background_visual == NULL && panel->background_type == DVZ_PANEL_BACKGROUND_NONE);
    AT(panel->border_visual == NULL && !panel->border.visible);
    AT(panel->titles[DVZ_PANEL_TITLE_SLOT_CENTER] == NULL);
    AT(panel->titles[DVZ_PANEL_TITLE_SLOT_LEFT] == NULL);
    AT(panel->titles[DVZ_PANEL_TITLE_SLOT_RIGHT] == NULL);
    AT(panel->bounds_visual == NULL && !panel->bounds_visible);
    AT(panel->colorbar_count == 0 && panel->legend_count == 0 && panel->pinned_readout_count == 0);
    AT(panel->lights.count == 2 && !panel->lights.explicit_set);
    AT(panel->lights.items[0] == figure->scene->default_ambient_light);
    AT(panel->lights.items[1] == figure->scene->default_directional_light);
    return 0;
}



/**
 * Reject the existing light reverse-edge allocation seam without mutable test-hook state.
 *
 * @param pointer old allocation
 * @param size requested allocation size
 * @return NULL to inject allocation failure
 */
static void* _panel_lifecycle_reject_realloc(void* pointer, DvzSize size)
{
    (void)pointer;
    (void)size;
    return NULL;
}



/**
 * Force the second default-light attachment to fail and restore global hooks before returning.
 *
 * @param figure destination figure
 * @return the failed constructor result
 */
static DvzPanel* _panel_lifecycle_fail_init(DvzFigure* figure)
{
    DvzLight* directional = figure->scene->default_directional_light;
    uint32_t capacity = directional->panel_capacity;
    // The first default light can attach, so failure must also undo its installed reverse edge.
    directional->panel_capacity = directional->panel_count;
    const DvzAllocator* previous = dvz_get_allocator();
    DvzAllocator failing = *previous;
    failing.realloc_fn = _panel_lifecycle_reject_realloc;
    dvz_set_allocator(&failing);
    DvzPanel* result = dvz_panel_full(figure);
    dvz_set_allocator(previous);
    directional->panel_capacity = capacity;
    return result;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Reuse one destroyed slot beyond the lifetime creation limit with fresh public/view identities.
 *
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
int test_scene_panel_slot_reuse(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(figure != NULL);
    DvzVisual* visual = dvz_point(scene, 0);
    AT(visual != NULL);
    DvzId previous = 0;
    for (uint32_t i = 0; i < 2 * DVZ_SCENE_MAX_PANELS + 3; i++)
    {
        DvzPanel* panel = dvz_panel_full(figure);
        AT(panel == &figure->panels[0]);
        AT(figure->panel_count == 1);
        AT(dvz_panel_id(panel) > previous);
        AT(panel->view2d_id > panel->id && panel->view3d_id > panel->view2d_id);
        previous = panel->view3d_id;
        AT(_panel_lifecycle_defaults(panel, figure) == 0);
        AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
        AT(dvz_panel_set_lights(panel, NULL, 0) == DVZ_OK);
        // These retained fields used to survive the partial destroy reset.
        panel->volume_occluder_visual = visual;
        panel->volume_occlusion_enabled = true;
        panel->scene_occlusion_enabled = true;
        panel->fly_pivot_marker_visual = visual;
        panel->view2d_domain_x_set = true;
        panel->view2d_domain_x = (DvzDataDomain){.min = 5, .max = 9};
        dvz_panel_destroy(panel);
        AT(dvz_panel_id(panel) == DVZ_ID_NONE);
        AT(scene->default_ambient_light->panel_count == 0);
        AT(scene->default_directional_light->panel_count == 0);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Preserve simultaneous capacity and live neighbors while filling destroyed interior slots.
 *
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
int test_scene_panel_slot_capacity(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(figure != NULL);
    DvzId ids[DVZ_SCENE_MAX_PANELS] = {0};
    for (uint32_t i = 0; i < DVZ_SCENE_MAX_PANELS; i++)
    {
        DvzPanel* panel = dvz_panel_full(figure);
        AT(panel == &figure->panels[i]);
        ids[i] = dvz_panel_id(panel);
    }
    AT(dvz_panel_full(figure) == NULL);
    const uint32_t holes[] = {0, DVZ_SCENE_MAX_PANELS / 2, DVZ_SCENE_MAX_PANELS - 1};
    for (uint32_t i = 0; i < 3; i++)
        dvz_panel_destroy(&figure->panels[holes[i]]);
    AT(figure->panel_count == DVZ_SCENE_MAX_PANELS);
    for (uint32_t i = 0; i < 3; i++)
    {
        DvzPanel* panel = dvz_panel_full(figure);
        AT(panel == &figure->panels[holes[i]]);
        AT(dvz_panel_id(panel) > ids[DVZ_SCENE_MAX_PANELS - 1]);
        AT(_panel_lifecycle_defaults(panel, figure) == 0);
    }
    AT(dvz_panel_full(figure) == NULL);
    for (uint32_t i = 0; i < DVZ_SCENE_MAX_PANELS; i++)
        if (i != holes[0] && i != holes[1] && i != holes[2])
            AT(dvz_panel_id(&figure->panels[i]) == ids[i]);
    AT(scene->default_ambient_light->panel_count == DVZ_SCENE_MAX_PANELS);
    AT(scene->default_directional_light->panel_count == DVZ_SCENE_MAX_PANELS);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Roll back failed initialization of a reused slot without truncating later live panels.
 *
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
int test_scene_panel_slot_init_failure(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(figure != NULL);
    for (uint32_t i = 0; i < 3; i++)
        AT(dvz_panel_full(figure) != NULL);
    DvzId last = dvz_panel_id(&figure->panels[2]);
    dvz_panel_destroy(&figure->panels[1]);
    AT(_panel_lifecycle_fail_init(figure) == NULL);
    AT(figure->panel_count == 3);
    AT(figure->panels[1].figure == NULL && dvz_panel_id(&figure->panels[1]) == DVZ_ID_NONE);
    AT(dvz_panel_id(&figure->panels[2]) == last);
    AT(scene->default_ambient_light->panel_count == 2);
    AT(scene->default_directional_light->panel_count == 2);
    DvzPanel* reused = dvz_panel_full(figure);
    AT(reused == &figure->panels[1]);
    AT(_panel_lifecycle_defaults(reused, figure) == 0);
    AT(figure->panel_count == 3);
    // Appending failure still rolls back the high-water mark, unlike failure in an interior hole.
    AT(_panel_lifecycle_fail_init(figure) == NULL);
    AT(figure->panel_count == 3 && figure->panels[3].figure == NULL);
    AT(dvz_panel_id(&figure->panels[2]) == last);
    AT(scene->default_ambient_light->panel_count == 3);
    AT(scene->default_directional_light->panel_count == 3);
    AT(dvz_panel_full(figure) == &figure->panels[3]);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Cancel old pending/taken work and keep already queued results stale across address reuse.
 *
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
int test_scene_panel_slot_query_lifetime(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzPanel* neighbor = dvz_panel_full(figure);
    AT(panel != NULL && neighbor != NULL);
    DvzId old_id = dvz_panel_id(panel);
    DvzQueryRequest request = dvz_query_request();
    request.target = DVZ_SCENE_TARGET_ITEM;
    request.request_id = 1;
    AT(dvz_panel_query_px(panel, 64, 64, &request) == DVZ_OK);
    request.request_id = 2;
    AT(dvz_panel_query_px(neighbor, 64, 64, &request) == DVZ_OK);
    dvz_panel_destroy(panel);
    AT(scene->pending_query_count == 1 && scene->pending_queries[0].panel == neighbor);
    DvzPanel* replacement = dvz_panel_full(figure);
    AT(replacement == panel && dvz_panel_id(replacement) != old_id);
    // The old request cannot execute on the replacement; the neighbor remains untouched.
    AT(scene->pending_query_count == 1 && scene->pending_queries[0].request.request_id == 2);

    request.request_id = 3;
    AT(dvz_panel_query_px(replacement, 64, 64, &request) == DVZ_OK);
    DvzPendingQueryRequest taken = {0};
    AT(_scene_query_take_pending(scene, 1, &taken));
    DvzSceneQueryStamp stamp = {0};
    AT(_scene_query_stamp_capture(replacement, &stamp));
    DvzQueryResult result = {
        .request_id = request.request_id,
        .freshness_serial = taken.freshness_serial,
        .scene_id = dvz_scene_id(scene),
        .figure_id = dvz_figure_id(figure),
        .panel_id = dvz_panel_id(replacement),
        .status = DVZ_QUERY_STATUS_MISS,
    };
    AT(_scene_query_push_result_stamped(
        scene, replacement, taken.freshness_serial, &stamp, &result));
    _scene_query_release_taken(scene, &taken);
    dvz_panel_destroy(replacement);
    replacement = dvz_panel_full(figure);
    AT(replacement == panel);
    AT(!_scene_query_stamp_current(replacement, &stamp));
    DvzQueryResult delivered = {0};
    AT(dvz_scene_poll_query(scene, &delivered));
    AT(delivered.request_id == 3 && delivered.panel_id == result.panel_id);
    AT(delivered.panel_id != dvz_panel_id(replacement));
    AT(delivered.status == DVZ_QUERY_STATUS_STALE_DROPPED && !delivered.hit);
    AT(!dvz_scene_poll_query(scene, &delivered));

    // A caller holding a taken request cannot push a current late result after destruction.
    request.request_id = 4;
    AT(dvz_panel_query_px(replacement, 64, 64, &request) == DVZ_OK);
    AT(_scene_query_take_pending(scene, 1, &taken));
    AT(_scene_query_stamp_capture(replacement, &stamp));
    result.request_id = request.request_id;
    result.freshness_serial = taken.freshness_serial;
    result.panel_id = dvz_panel_id(replacement);
    dvz_panel_destroy(replacement);
    replacement = dvz_panel_full(figure);
    AT(replacement == panel);
    AT(_scene_query_push_result_stamped(
        scene, replacement, taken.freshness_serial, &stamp, &result));
    _scene_query_release_taken(scene, &taken);
    AT(scene->query_result_count == 0);
    AT(scene->pending_query_count == 1 && scene->pending_queries[0].panel == neighbor);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Detach reverse policy/controller edges without destroying externally supplied hover state.
 *
 * @param suite test context
 * @param item test descriptor
 * @return zero on success
 */
int test_scene_panel_slot_interaction_lifetime(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = dvz_figure(scene, 128, 128, 0);
    AT(figure != NULL);
    DvzPanel* panel = dvz_panel_full(figure);
    AT(panel != NULL);
    DvzInteractionPolicy* policy = dvz_interaction(scene);
    DvzInteractionPolicy* other = dvz_interaction(scene);
    AT(policy != NULL && other != NULL);
    AT(dvz_interaction_bind_panel(policy, panel) == DVZ_OK);
    AT(dvz_interaction_bind_panel(other, panel) == DVZ_OK);
    DvzHoverDesc hover_desc = dvz_hover_desc();
    DvzHover* hover = dvz_hover(scene, &hover_desc);
    DvzSelectionDesc selection_desc = dvz_selection_desc();
    DvzSelection* selection = dvz_selection(scene, &selection_desc);
    AT(hover != NULL && selection != NULL);
    DvzItemInteractionDesc desc = dvz_item_interaction_desc();
    desc.hover = hover;
    desc.selection = selection;
    DvzItemInteraction* old = dvz_item_interaction(panel, &desc);
    AT(old != NULL);
    old->hover_pointer_valid = true;
    old->hover_needs_refresh = true;
    old->hover_figure_position[0] = 64;
    old->hover_figure_position[1] = 64;
    _scene_item_interaction_refresh_queries(figure);
    AT(scene->pending_query_count == 1);
    dvz_panel_destroy(panel);
    AT(!old->active && old->panel == NULL && old->scene == NULL);
    AT(policy->panel == NULL && other->panel == NULL);
    AT(policy->scene == scene && other->scene == scene);
    AT(hover->scene == scene && selection->scene == scene);
    AT(scene->pending_query_count == 0);
    DvzPanel* replacement = dvz_panel_full(figure);
    AT(replacement == panel && replacement->item_interaction == NULL);
    AT(dvz_figure_process_queries(figure, NULL, NULL) == 0);
    AT(scene->pending_query_count == 0 && scene->query_result_count == 0);
    AT(dvz_interaction_bind_panel(policy, replacement) == DVZ_OK);
    DvzItemInteraction* current = dvz_item_interaction(replacement, &desc);
    AT(current != NULL && current != old);
    current->hover_pointer_valid = true;
    current->hover_needs_refresh = true;
    current->hover_figure_position[0] = 64;
    current->hover_figure_position[1] = 64;
    _scene_item_interaction_refresh_queries(figure);
    AT(scene->pending_query_count == 1);
    AT(scene->pending_queries[0].panel == replacement);
    AT(scene->pending_queries[0].item_interaction == current);
    dvz_panel_destroy(replacement);
    dvz_scene_destroy(scene);
    return 0;
}
