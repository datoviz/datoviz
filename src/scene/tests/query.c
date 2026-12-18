/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene query tests                                                                            */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <string.h>

#include "../../drp2/_stream.h"
#include "../query/internal.h"
#include "../visuals/image/internal.h"
#include "../visuals/mesh/internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "controller_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/drp2.h"
#include "datoviz/geom.h"
#include "datoviz/scene/panzoom.h"
#include "datoviz/vk/gpu_ctx.h"
#include "domain/field_internal.h"
#include "frame_plan/emit.h"
#include "helpers.h"
#include "interaction/internal.h"
#include "test_scene.h"
#include "testing.h"
#include "visuals/stroke/internal.h"



/*************************************************************************************************/
/*  Macros                                                                                       */
/*************************************************************************************************/

#define TST_SCENE_QUERY_GPU_CASE(test)                                                            \
    do                                                                                            \
    {                                                                                             \
        TstCaseDesc _tst_desc = tst_case_desc(#test, #test, (test));                              \
        _tst_desc.tags = tags;                                                                    \
        _tst_desc.resources = TST_RES_CPU | TST_RES_GPU | TST_RES_VULKAN;                         \
        _tst_desc.isolation = TST_ISOLATION_PROCESS;                                              \
        _tst_desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;                                     \
        tst_suite_add_case((suite), _tst_desc);                                                   \
    } while (0)

#define TST_SCENE_QUERY_REQUIRE_VKLITE(ctx)                                                       \
    do                                                                                            \
    {                                                                                             \
        if (!_scene_vklite_runtime_available())                                                   \
        {                                                                                         \
            tst_skip((ctx), "Vulkan instance creation failed");                                   \
            return 0;                                                                             \
        }                                                                                         \
    } while (0)


/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

static bool _test_query_project_visible(
    DvzMVP* mvp, const vec3 position, uint32_t width, uint32_t height, double* out_x,
    double* out_y)
{
    ANN(mvp);
    ANN(position);
    ANN(out_x);
    ANN(out_y);
    vec4 world = {position[0], position[1], position[2], 1.0f};
    vec4 model = {0};
    vec4 view = {0};
    vec4 clip = {0};
    glm_mat4_mulv(mvp->model, world, model);
    glm_mat4_mulv(mvp->view, model, view);
    glm_mat4_mulv(mvp->proj, view, clip);
    if (fabsf(clip[3]) <= 1e-6f)
        return false;
    float ndc_x = clip[0] / clip[3];
    float ndc_y = clip[1] / clip[3];
    *out_x = (double)(0.5f * (ndc_x + 1.0f) * (float)width);
    *out_y = (double)(0.5f * (1.0f - ndc_y) * (float)height);
    return true;
}


int test_scene_query_registry_covers_active_visual_families(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    const DvzSceneVisualFamily families[] = {
        DVZ_SCENE_VISUAL_FAMILY_POINT,        DVZ_SCENE_VISUAL_FAMILY_PIXEL,
        DVZ_SCENE_VISUAL_FAMILY_MARKER,       DVZ_SCENE_VISUAL_FAMILY_SPHERE,
        DVZ_SCENE_VISUAL_FAMILY_VECTOR,       DVZ_SCENE_VISUAL_FAMILY_SEGMENT,
        DVZ_SCENE_VISUAL_FAMILY_PATH,         DVZ_SCENE_VISUAL_FAMILY_PRIMITIVE,
        DVZ_SCENE_VISUAL_FAMILY_MESH,         DVZ_SCENE_VISUAL_FAMILY_IMAGE,
        DVZ_SCENE_VISUAL_FAMILY_LABELS,       DVZ_SCENE_VISUAL_FAMILY_VOLUME,
        DVZ_SCENE_VISUAL_FAMILY_TEXT,         DVZ_SCENE_VISUAL_FAMILY_GLYPH,
        DVZ_SCENE_VISUAL_FAMILY_STOCK_MARKER,
    };
    const uint32_t family_count = sizeof(families) / sizeof(families[0]);
    AT(_dvz_scene_query_registry_count() == family_count);

    for (uint32_t i = 0; i < family_count; i++)
    {
        const DvzSceneQueryFamilyOps* ops = _dvz_scene_query_registry_find(families[i]);
        ANN(ops);
        AT(ops->family == families[i]);
        AT(ops->name != NULL);
    }
    AT(_dvz_scene_query_registry_find(DVZ_SCENE_VISUAL_FAMILY_NONE) == NULL);
    return 0;
}



int test_scene_query_rejects_untyped_render_plan(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzFramePlan* plan = dvz_frame_plan("figure.query.untyped_metadata", 1);
    ANN(plan);
    AT(dvz_frame_plan_render_metadata_complete(plan));

    AT(dvz_frame_plan_render(plan, "panel.query", "target.query", true));
    AT(dvz_frame_plan_render_visual(plan, "query0"));
    AT(!dvz_frame_plan_render_metadata_complete(plan));

    DvzFramePlanVisualMeta metadata = {0};
    metadata.has_metadata = true;
    AT(dvz_frame_plan_render_visual_metadata(plan, &metadata));
    AT(dvz_frame_plan_render_metadata_complete(plan));

    dvz_frame_plan_destroy(plan);
    return 0;
}



int test_scene_query_queue_processes_native_results(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 200, 100, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.25f, .y = 0.5f, .width = 0.5f, .height = 0.25f});
    ANN(panel);

    AT(dvz_panel_query_px(
           panel, 10.0, 20.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 11, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(scene->pending_query_count == 1);

    // A semantic-only runtime (no device): no visual can answer, so no GPU work is needed.
    DvzDrp2RuntimeConfig runtime_cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    runtime_cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(scene->pending_query_count == 0);
    AT(scene->query_result_count == 1);

    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 11);
    AT(result.status == DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL);
    AT(result.scene_id == dvz_scene_id(scene));
    AT(result.figure_id == dvz_figure_id(figure));
    AT(result.panel_id == dvz_panel_id(panel));
    AC(result.panel_position[0], 10.0, 1e-12);
    AC(result.panel_position[1], 20.0, 1e-12);
    AT(result.framebuffer_position[0] == 60);
    AT(result.framebuffer_position[1] == 70);
    AT(!dvz_scene_poll_query(scene, &result));

    dvz_drp2_runtime_destroy(runtime);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Queue one request, then take it from the queue as a deferred (GPU readback) execution does.
 *
 * @param panel the panel
 * @param request_id the request id
 * @param out_taken output taken request
 * @return whether the request's freshness scope is held
 */
static bool
_scope_queue_and_take(DvzPanel* panel, uint64_t request_id, DvzPendingQueryRequest* out_taken)
{
    DvzScene* scene = panel->figure->scene;
    if (dvz_panel_query_px(
            panel, 4.0, 4.0,
            &(DvzQueryRequest){
                DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
                .target = DVZ_SCENE_TARGET_ITEM}) != 0)
        return false;
    for (uint32_t i = scene->pending_query_count; i > 0; i--)
    {
        if (scene->pending_queries[i - 1].request.request_id == request_id &&
            scene->pending_queries[i - 1].panel == panel)
            return _scene_query_take_pending(scene, i - 1, out_taken);
    }
    return false;
}



/**
 * Complete a taken request with a hit naming its own serial, as a resolved readback does.
 *
 * @param scene the scene
 * @param taken the taken request
 * @param held whether its scope is held
 * @param out_observed output: whether the bridge observation would record the result
 * @return whether the push succeeded
 */
static bool _scope_complete(
    DvzScene* scene, const DvzPendingQueryRequest* taken, bool held, bool* out_observed)
{
    DvzSceneQueryStamp stamp = {0};
    (void)_scene_query_stamp_capture(taken->panel, &stamp);
    DvzQueryResult result = {0};
    result.request_id = taken->request.request_id;
    result.freshness_serial = taken->freshness_serial;
    result.status = DVZ_QUERY_STATUS_HIT;
    result.hit = true;
    result.resolved_target = DVZ_SCENE_TARGET_ITEM;
    result.resolved_id = taken->freshness_serial;
    DvzQueryResult delivered = {0};
    *out_observed = _scene_query_result_delivery(
        scene, taken->panel, taken->freshness_serial, &stamp, &result, &delivered);
    bool pushed = _scene_query_push_result_stamped(
        scene, taken->panel, taken->freshness_serial, &stamp, &result);
    if (held)
        _scene_query_release_taken(scene, taken);
    return pushed;
}



/**
 * Latest-wins freshness keeps working after far more distinct request ids than scope slots.
 *
 * Natively processed requests and deferred (readback-style) completions both run past the scope
 * capacity without a full-table error. A deferred request superseded by a newer request with the
 * same id, which is then abandoned, is still dropped when it completes after hundreds of other
 * ids, and is not observed; the next request with that id is delivered. Request ids stay scoped
 * per panel. When every scope holds an outstanding request, a new id is rejected without being
 * queued, a held id is still admitted, and a new id is admitted again once a hold is released.
 *
 * @param suite test context
 * @param item test metadata
 * @return test status
 */
int test_scene_query_scope_lifecycle_beyond_capacity(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 32, 0);
    ANN(figure);
    DvzPanel* left = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 0.5f, 1.0f});
    DvzPanel* right = dvz_panel(figure, &(DvzPanelDesc){0.5f, 0.0f, 0.5f, 1.0f});
    ANN(left);
    ANN(right);
    DvzDrp2RuntimeConfig runtime_cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    runtime_cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    const uint32_t lifetime_ids = 3 * DVZ_SCENE_MAX_REQUEST_SCOPES;
    tst_log_capture_begin(suite);

    /* Native processing of many distinct ids, one at a time. */
    for (uint64_t id = 1; id <= lifetime_ids; id++)
    {
        AT(dvz_panel_query_px(
               left, 4.0, 4.0,
               &(DvzQueryRequest){
                   DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = id,
                   .target = DVZ_SCENE_TARGET_ITEM}) == 0);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
        DvzQueryResult result = {0};
        AT(dvz_scene_poll_query(scene, &result));
        AT(result.request_id == id);
        AT(result.status == DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL);
        AT(!dvz_scene_poll_query(scene, &result));
    }

    /* A deferred request A1, superseded by A2 which is then abandoned, stays in flight while
     * hundreds of other ids are queued and completed. */
    const uint64_t a_id = 100000;
    DvzPendingQueryRequest a1 = {0};
    const bool a1_held = _scope_queue_and_take(left, a_id, &a1);
    AT(a1_held);
    DvzPendingQueryRequest a2 = {0};
    const bool a2_held = _scope_queue_and_take(left, a_id, &a2);
    AT(a2_held);
    AT(a2.freshness_serial > a1.freshness_serial);
    _scene_query_release_taken(scene, &a2);
    for (uint64_t id = 200000; id < 200000 + lifetime_ids; id++)
    {
        DvzPendingQueryRequest other = {0};
        const bool held = _scope_queue_and_take(left, id, &other);
        AT(held);
        bool observed = false;
        AT(_scope_complete(scene, &other, held, &observed));
        AT(observed);
        DvzQueryResult result = {0};
        AT(dvz_scene_poll_query(scene, &result));
        AT(result.request_id == id);
        AT(result.status == DVZ_QUERY_STATUS_HIT);
        AT(result.resolved_id == other.freshness_serial);
    }

    /* A1 completes late: superseded, so neither observed nor delivered. */
    bool observed = true;
    AT(_scope_complete(scene, &a1, a1_held, &observed));
    AT(!observed);
    DvzQueryResult result = {0};
    AT(!dvz_scene_poll_query(scene, &result));

    /* The next request with the same id is current again. */
    DvzPendingQueryRequest a3 = {0};
    const bool a3_held = _scope_queue_and_take(left, a_id, &a3);
    AT(_scope_complete(scene, &a3, a3_held, &observed));
    AT(observed);
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.request_id == a_id);
    AT(result.status == DVZ_QUERY_STATUS_HIT);
    AT(result.resolved_id == a3.freshness_serial);

    /* Same id on another panel is a separate scope: it neither supersedes nor is superseded. */
    DvzPendingQueryRequest l1 = {0};
    const bool l1_held = _scope_queue_and_take(left, 7, &l1);
    DvzPendingQueryRequest r1 = {0};
    const bool r1_held = _scope_queue_and_take(right, 7, &r1);
    AT(_scope_complete(scene, &l1, l1_held, &observed));
    AT(observed);
    AT(_scope_complete(scene, &r1, r1_held, &observed));
    AT(observed);
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 7 && result.resolved_id == l1.freshness_serial);
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 7 && result.resolved_id == r1.freshness_serial);

    AT(!_captured_log_contains(suite, "every freshness scope"));
    AT(scene->query_scope_count <= DVZ_SCENE_MAX_REQUEST_SCOPES);

    /* Saturation: every scope holds an outstanding deferred request. */
    DvzPendingQueryRequest held[DVZ_SCENE_MAX_REQUEST_SCOPES] = {0};
    for (uint32_t i = 0; i < DVZ_SCENE_MAX_REQUEST_SCOPES; i++)
        AT(_scope_queue_and_take(left, 300000 + i, &held[i]));
    AT(scene->query_scope_count == DVZ_SCENE_MAX_REQUEST_SCOPES);
    /* A new id is rejected without queueing anything. */
    const uint32_t pending_before = scene->pending_query_count;
    AT_EXPECTED_ERROR_STRICT(
        suite, dvz_panel_query_px(
                   left, 4.0, 4.0,
                   &(DvzQueryRequest){
                       DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 400000,
                       .target = DVZ_SCENE_TARGET_ITEM}) != 0);
    AT(scene->pending_query_count == pending_before);
    /* A held id keeps its scope: the newer request is admitted and supersedes the held one. */
    DvzPendingQueryRequest newer = {0};
    const bool newer_held = _scope_queue_and_take(left, 300000, &newer);
    AT(newer_held);
    AT(_scope_complete(scene, &held[0], true, &observed));
    AT(!observed);
    AT(_scope_complete(scene, &newer, newer_held, &observed));
    AT(observed);
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 300000 && result.resolved_id == newer.freshness_serial);
    /* Once a hold is released, its idle scope is reclaimed and the new id is admitted. */
    DvzPendingQueryRequest fresh = {0};
    const bool fresh_held = _scope_queue_and_take(left, 400000, &fresh);
    AT(fresh_held);
    AT(_scope_complete(scene, &fresh, fresh_held, &observed));
    AT(observed);
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 400000 && result.resolved_id == fresh.freshness_serial);
    for (uint32_t i = 1; i < DVZ_SCENE_MAX_REQUEST_SCOPES; i++)
    {
        AT(_scope_complete(scene, &held[i], true, &observed));
        AT(observed);
        AT(dvz_scene_poll_query(scene, &result));
        AT(result.request_id == 300000 + i);
    }
    AT(!dvz_scene_poll_query(scene, &result));

    dvz_drp2_runtime_destroy(runtime);
    dvz_scene_destroy(scene);
    return 0;
}



int test_scene_query_queue_coalesces_pending_requests(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);
    _dvz_scene_query_timing_enable(scene, true);

    AT(dvz_panel_query_px(
           panel, 8.0, 8.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 12, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_panel_query_px(
           panel, 16.0, 16.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 12, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(scene->pending_query_count == 1);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 1);
    DvzSceneQueryTiming timing = {0};
    AT(_dvz_scene_query_timing_get(scene, &timing));
    AT(timing.superseded_count == 1);
    AT(timing.coalesced_count == 0);
    AT(timing.completed_count == 1);
    AT(timing.submitted_count == 0);

    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.request_id == 12);
    AC(result.panel_position[0], 16.0, 1e-12);
    AC(result.panel_position[1], 16.0, 1e-12);
    AT(!dvz_scene_poll_query(scene, &result));

    dvz_scene_destroy(scene);
    return 0;
}



int test_scene_query_queue_preserves_panel_local_y_orientation(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 100, 100, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.10f, .y = 0.10f, .width = 0.80f, .height = 0.80f});
    ANN(panel);

    AT(dvz_panel_query_px(
           panel, 2.0, 5.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 21, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_panel_query_px(
           panel, 2.0, 75.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 22, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(scene->pending_query_count == 2);
    AC(scene->pending_queries[0].y, 5.0, 1e-12);
    AC(scene->pending_queries[1].y, 75.0, 1e-12);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 2);

    DvzQueryResult top = {0};
    DvzQueryResult bottom = {0};
    AT(dvz_scene_poll_query(scene, &top));
    AT(dvz_scene_poll_query(scene, &bottom));
    AT(top.request_id == 21);
    AT(bottom.request_id == 22);
    AC(top.panel_position[1], 5.0, 1e-12);
    AC(bottom.panel_position[1], 75.0, 1e-12);
    AT(top.framebuffer_position[1] == 15);
    AT(bottom.framebuffer_position[1] == 85);
    AT(!dvz_scene_poll_query(scene, &bottom));

    dvz_scene_destroy(scene);
    return 0;
}


int test_scene_query_deferred_guide_targets_are_unsupported(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 100, 80, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.10f, .y = 0.25f, .width = 0.80f, .height = 0.50f});
    ANN(panel);

    AT(dvz_panel_query_px(
           panel, 12.0, 18.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
               .request_id = 501,
               .target = DVZ_SCENE_TARGET_GUIDE,
           }) == 0);
    AT(dvz_panel_query_px(
           panel, 40.0, 4.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
               .request_id = 502,
               .target = DVZ_SCENE_TARGET_ALL_RENDERED,
           }) == 0);
    AT(scene->pending_query_count == 2);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 2);

    DvzQueryResult guide = {0};
    DvzQueryResult all_rendered = {0};
    AT(dvz_scene_poll_query(scene, &guide));
    AT(dvz_scene_poll_query(scene, &all_rendered));

    AT(guide.request_id == 501);
    AT(!guide.hit);
    AT(guide.status == DVZ_QUERY_STATUS_UNSUPPORTED_TARGET);
    AT(guide.raw_target == DVZ_SCENE_TARGET_GUIDE);
    AT(guide.resolved_target == DVZ_SCENE_TARGET_GUIDE);
    AT(guide.visual_id == 0);
    AC(guide.panel_position[0], 12.0, 1e-12);
    AC(guide.panel_position[1], 18.0, 1e-12);

    AT(all_rendered.request_id == 502);
    AT(!all_rendered.hit);
    AT(all_rendered.status == DVZ_QUERY_STATUS_UNSUPPORTED_TARGET);
    AT(all_rendered.raw_target == DVZ_SCENE_TARGET_ALL_RENDERED);
    AT(all_rendered.resolved_target == DVZ_SCENE_TARGET_ALL_RENDERED);
    AT(all_rendered.visual_id == 0);
    AC(all_rendered.panel_position[0], 40.0, 1e-12);
    AC(all_rendered.panel_position[1], 4.0, 1e-12);
    AT(!dvz_scene_poll_query(scene, &all_rendered));

    dvz_scene_destroy(scene);
    return 0;
}



int test_scene_query_volume_sample_is_explicitly_unsupported(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_SAMPLE);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 33, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, NULL, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 33);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(query.visual_id == _scene_visual_public_id(scene, volume));
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Reject paint the ordered query pass cannot compose instead of leaking face IDs or background
 * hits: a fixed-controller paint attachment, for every target.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scene_query_paint_composition_is_explicitly_unsupported(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);
    DvzPolygon* polygon = dvz_polygon(scene, 0);
    const dvec2 outer[4] = {{-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}};
    AT(dvz_polygon_set_geometry(
           polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                     .outer = {.xy = outer, .count = 4}}) == 0);
    AT(dvz_polygon_set_id(polygon, 12345) == 0);
    DvzComposite* composite = dvz_polygon_composite(polygon, 0);
    ANN(composite);
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.controller_mode = DVZ_CONTROLLER_FIXED;
    AT(dvz_panel_add_composite(panel, composite, &attach) == 0);
    DvzVisual* fill = dvz_composite_visual(composite, "fill");
    DvzVisual* stroke = dvz_composite_visual(composite, "stroke");
    ANN(fill);
    ANN(stroke);
    AT(dvz_visual_set_paint(fill, false) != DVZ_OK);
    AT(dvz_visual_set_paint(stroke, false) != DVZ_OK);
    AT(fill->paint && stroke->paint);
    dvz_visual_set_query_capabilities(fill, 0);
    dvz_visual_set_query_capabilities(stroke, 0);

    /* A later world attachment must not bypass paint's separate composition phase. */
    DvzVisual* background = dvz_point(scene, 0);
    const vec3 position[1] = {{0, 0, 0}};
    AT(dvz_visual_set_data(background, "position", position, 1) == 0);
    dvz_visual_set_query_capabilities(background, DVZ_QUERY_CAPABILITY_ITEM);
    attach = dvz_visual_attach_desc();
    attach.z_layer = 100;
    AT(dvz_panel_add_visual(panel, background, &attach) == 0);

    const DvzSceneTargetKind targets[] = {
        DVZ_SCENE_TARGET_NONE, DVZ_SCENE_TARGET_ITEM, DVZ_SCENE_TARGET_OBJECT,
        DVZ_SCENE_TARGET_FACE, DVZ_SCENE_TARGET_TRIANGLE,
    };
    for (uint32_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
    {
        DvzQueryRequest request = dvz_query_request();
        request.request_id = 700 + i;
        request.target = targets[i];
        AT(dvz_panel_query_px(panel, 32, 32, &request) == 0);
        AT(dvz_figure_process_queries(figure, NULL, NULL) == 1);
        DvzQueryResult result = {0};
        AT(dvz_scene_poll_query(scene, &result));
        AT(!result.hit);
        AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
        AT(result.visual_id == _scene_visual_public_id(scene, fill));
        AT(result.item_id == 0);
        AT(result.face_id == 0);
    }

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Hidden and empty paint must not turn a no-contribution panel into an error.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scene_query_ignores_hidden_and_empty_paint(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);
    DvzVisual* paint = dvz_point(scene, 0);
    paint->paint = true;
    dvz_visual_set_query_capabilities(paint, 0);
    AT(dvz_panel_add_visual(panel, paint, NULL) == 0);
    for (uint32_t i = 0; i < 2; i++)
    {
        if (i == 1)
        {
            const vec3 position[1] = {{0, 0, 0}};
            AT(dvz_visual_set_data(paint, "position", position, 1) == 0);
            AT(dvz_visual_set_visible(paint, false) == 0);
        }
        AT(dvz_panel_query_px(panel, 32, 32, NULL) == 0);
        AT(dvz_figure_process_queries(figure, NULL, NULL) == 1);
        DvzQueryResult result = {0};
        AT(dvz_scene_poll_query(scene, &result));
        AT(!result.hit);
        AT(result.status == DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL);
        AT(result.visual_id == 0);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Exclude provably transparent paint from both guards and ordinary family queries.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
static int test_scene_query_ignores_zero_effective_alpha_paint(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0, 0, 1, 1});
    ANN(panel);
    DvzPolygon* polygon = dvz_polygon(scene, 0);
    const dvec2 outer[4] = {{-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}};
    AT(dvz_polygon_set_geometry(
           polygon, &(DvzPolygonDesc){DVZ_STRUCT_INIT_FIELDS(DvzPolygonDesc),
                                     .outer = {.xy = outer, .count = 4}}) == DVZ_OK);
    AT(dvz_polygon_set_stroke_color(polygon, (DvzColor){0, 0, 0, 0}) == DVZ_OK);
    DvzComposite* composite = dvz_polygon_composite(polygon, 0);
    ANN(composite);
    AT(dvz_panel_add_composite(panel, composite, NULL) == DVZ_OK);
    DvzVisual* fill = dvz_composite_visual(composite, "fill");
    ANN(fill);
    AT(!dvz_composite_visual(composite, "stroke")->visible);
    dvz_visual_set_query_capabilities(
        fill, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE);
    const DvzSceneTargetKind targets[] = {DVZ_SCENE_TARGET_ITEM, DVZ_SCENE_TARGET_FACE};
    for (uint32_t state = 0; state < 3; state++)
    {
        DvzMaterialDesc material = dvz_material_desc();
        material.model = DVZ_MATERIAL_MODEL_UNLIT;
        material.alpha_mode = DVZ_ALPHA_BLENDED;
        material.opacity = state == 0 ? 0 : 1;
        material.base_color_factor[3] = state == 1 ? 0 : 1;
        AT(dvz_visual_set_material(fill, &material) == DVZ_OK);
        for (uint32_t i = 0; i < 2; i++)
        {
            DvzQueryRequest request = dvz_query_request();
            request.target = targets[i];
            AT(dvz_panel_query_px(panel, 32, 32, &request) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, NULL, NULL) == 1);
            DvzQueryResult result = {0};
            AT(dvz_scene_poll_query(scene, &result));
            AT(!result.hit);
            /* Contributing paint needs the GPU paint pass; without a runtime it fails closed. */
            const DvzQueryStatus expected =
                state < 2 ? DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL :
                i == 0    ? DVZ_QUERY_STATUS_GPU_EXEC_FAILED :
                            DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
            AT(result.status == expected);
            AT(result.visual_id == (state < 2 ? 0 : _scene_visual_public_id(scene, fill)));
            AT(result.item_id == 0 && result.face_id == 0);
        }
    }
    /* Excluded semantic spans must not reappear through family query capabilities. */
    for (uint32_t i = 0; i < fill->draw_span_count; i++)
        fill->draw_spans[i].index_count = 0;
    AT(dvz_panel_query_px(panel, 32, 32, NULL) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, NULL, NULL) == 1);
    DvzQueryResult result = {0};
    AT(dvz_scene_poll_query(scene, &result));
    AT(result.status == DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL);
    AT(!result.hit && result.visual_id == 0);
    dvz_scene_destroy(scene);
    return 0;
}



int test_scene_query_skips_fixed_visuals(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_panel_add_visual(
           panel, point, &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .controller_mode = DVZ_CONTROLLER_FIXED}) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 37, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 37);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL);
    AT(query.visual_id == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure query processing fails explicitly when no supported profile remains.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
int test_scene_query_rejects_missing_query_profile(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_panel_add_visual(panel, point, NULL) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 38, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.query_profile_u32_r32 = false;
    caps.query_profile_u64_rg32 = false;
    caps.query_profile_u64_2xr32 = false;
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 38);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE);
    AT(query.profile == DVZ_QUERY_PROFILE_UNSUPPORTED);
    AT(query.visual_id == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure automatic profile selection does not choose the deferred two-attachment query profile.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
int test_scene_query_does_not_auto_select_2xr32_profile(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_panel_add_visual(panel, point, NULL) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 40, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.query_profile_u32_r32 = false;
    caps.query_profile_u64_rg32 = false;
    caps.query_profile_u64_2xr32 = true;
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 40);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE);
    AT(query.profile == DVZ_QUERY_PROFILE_UNSUPPORTED);
    AT(query.visual_id == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure family execution rejects a requested profile it cannot decode.
 *
 * @param suite test context
 * @param item test case
 * @return 0 on success
 */
int test_scene_query_rejects_family_unsupported_profile(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* point = dvz_point(scene, 0);
    ANN(point);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_panel_add_visual(panel, point, NULL) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
               .request_id = 39,
               .target = DVZ_SCENE_TARGET_ITEM,
               .profile = DVZ_QUERY_PROFILE_U64_RG32,
           }) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, NULL, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 39);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE);
    AT(query.profile == DVZ_QUERY_PROFILE_U64_RG32);
    AT(query.visual_id == _scene_visual_public_id(scene, point));
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Resolve individual texels when the source image is wider than the query viewport.
 *
 * @param suite active suite
 * @param item active case
 * @return zero on success
 */
int test_scene_image_query_preserves_subpixel_texels(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);
    DvzGpuCtxConfig cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true,
        .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&cfg, &features);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&cfg);
    ANN(ctx);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 256, 256, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    vec3 positions[4] = {{-1, 1, 0}, {-1, -1, 0}, {1, 1, 0}, {1, -1, 0}};
    vec2 uv[4] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
    enum
    {
        WIDTH = 2048,
        HEIGHT = 8
    };
    uint8_t* pixels = dvz_calloc(WIDTH * HEIGHT, 4);
    ANN(pixels);
    for (uint32_t i = 0; i < WIDTH * HEIGHT; i++)
        pixels[4 * i + 3] = 255;
    const uint32_t texels[2][2] = {{260, 1}, {1796, 6}};
    const uint8_t colors[2][4] = {{255, 0, 255, 255}, {0, 255, 255, 255}};
    for (uint32_t i = 0; i < 2; i++)
        dvz_memcpy(pixels + 4 * (texels[i][1] * WIDTH + texels[i][0]), 4, colors[i], 4);
    AT(dvz_visual_set_data(image, "position", positions, 4) == DVZ_OK);
    AT(dvz_visual_set_data(image, "texcoords", uv, 4) == DVZ_OK);
    AT(_scene_visual_set_texture_rgba8(image, pixels, WIDTH, HEIGHT, WIDTH * HEIGHT * 4) ==
       DVZ_OK);
    dvz_free(pixels);
    AT(dvz_visual_set_query_capabilities(
           image, DVZ_QUERY_CAPABILITY_PIXEL | DVZ_QUERY_CAPABILITY_SAMPLE) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, image, NULL) == DVZ_OK);
    DvzDrp2RuntimeConfig rcfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&rcfg);
    ANN(runtime);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    for (uint32_t view = 0; view < 3; view++)
    {
        const double tx = view == 0 ? 0.0 : 0.125;
        const double ty = view == 0 ? 0.0 : 0.25;
        mat4 model = GLM_MAT4_IDENTITY_INIT;
        model[3][0] = (float)tx;
        model[3][1] = (float)ty;
        AT(dvz_visual_set_transform(image, model) == DVZ_OK);
        if (view == 2)
        {
            DvzCameraDesc camera = dvz_camera_desc();
            camera.projection.fov_y = DVZ_PI / 2.0f;
            AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        }
        // A 90-degree camera at z=3 maps the z=0 plane to NDC divided by three.
        const double distance = view == 2 ? 3.0 : 1.0;
        // Filtered perspective sampling has raster-interpolation error under minification;
        // this fixture qualifies exact source-texel selection there through PIXEL only.
        const uint32_t modes = view == 2 ? 1 : 2;
        for (uint32_t mode = 0; mode < modes; mode++)
        {
            for (uint32_t i = 0; i < 2; i++)
            {
                // Source texel centres map to these fractional logical pixel coordinates.
                const double u = (texels[i][0] + 0.5) / WIDTH;
                const double v = (texels[i][1] + 0.5) / HEIGHT;
                const double x = 128.0 * (1.0 + (2.0 * u - 1.0 + tx) / distance);
                const double y = 128.0 * (1.0 - (1.0 - 2.0 * v + ty) / distance);
                DvzQueryRequest request = {
                    DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                    .request_id = 100 + 4 * view + 2 * mode + i,
                    .target = mode == 0 ? DVZ_SCENE_TARGET_PIXEL : DVZ_SCENE_TARGET_SAMPLE,
                };
                AT(dvz_panel_query_px(panel, x, y, &request) == DVZ_OK);
                AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
                DvzQueryResult q = {0};
                AT(dvz_scene_poll_query(scene, &q));
                AT(q.request_id == request.request_id && q.hit);
                AT(q.status == DVZ_QUERY_STATUS_HIT && q.has_display_rgba);
                for (uint32_t c = 0; c < 4; c++)
                {
                    if (fabs(q.display_rgba[c] - colors[i][c] / 255.0) > 2.0 / 255.0)
                        log_error(
                            "image precision view=%u mode=%u texel=%u channel=%u x=%g y=%g "
                            "actual=%g expected=%g",
                            view, mode, i, c, x, y, q.display_rgba[c], colors[i][c] / 255.0);
                    AC(q.display_rgba[c], colors[i][c] / 255.0, 2.0 / 255.0);
                }
                AT(!dvz_scene_poll_query(scene, &q));
            }
        }
    }
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Ensure image sample queries resolve through the native GPU value path.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_image_query_resolves_sample(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_SAMPLE);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4] = {0};
    for (uint32_t i = 0; i < 16; i++)
    {
        pixels[4 * i + 0] = 64;
        pixels[4 * i + 1] = 128;
        pixels[4 * i + 2] = 255;
        pixels[4 * i + 3] = 255;
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 35, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 35);
    AT(query.hit);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_id == _scene_visual_public_id(scene, image));
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_IMAGE);
    AT(query.raw_target == DVZ_SCENE_TARGET_SAMPLE);
    AT(query.resolved_target == DVZ_SCENE_TARGET_SAMPLE);
    AT(query.value_kind == DVZ_QUERY_VALUE_VEC4);
    AC(query.vector[0], 0.05126946, 1e-3);
    AC(query.vector[1], 0.2158605, 1e-3);
    AT(query.vector[2] > 0.9);
    AT(query.vector[3] > 0.9);
    AT(query.has_display_rgba);
    AC(query.display_rgba[0], 64.0 / 255.0, 1e-3);
    AC(query.display_rgba[1], 128.0 / 255.0, 1e-3);
    AC(query.display_rgba[2], 1.0, 1e-3);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


int test_scene_image_query_plan_preserves_linear_color_role(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    vec3 positions[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    DvzColor pixels[4] = {
        {128, 128, 128, 255},
        {128, 128, 128, 255},
        {128, 128, 128, 255},
        {128, 128, 128, 255},
    };

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_COLOR,
                   .color_role = DVZ_COLOR_ROLE_LINEAR_COLOR,
                   .width = 2,
                   .height = 2,
                   .depth = 1,
               });
    ANN(field);
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                   .data = pixels,
                   .bytes_per_row = 2 * sizeof(DvzColor),
                   .rows_per_image = 2,
               }) == DVZ_OK);
    AT(dvz_visual_set_data(image, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(dvz_visual_set_field(image, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzPendingQueryRequest pending = {
        .panel = panel,
        .x = 32.0,
        .y = 32.0,
        .request =
            (DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 3501,
                              .target = DVZ_SCENE_TARGET_SAMPLE},
    };
    DvzSceneQueryScratch scratch = {0};
    vec2 request_ndc = {0.0f, 0.0f};
    AT(_scene_image_query_plan(panel, image, NULL, &pending, request_ndc, true, &scratch));
    ANN(scratch.plan);

    char* json = dvz_frame_plan_json(scratch.plan);
    ANN(json);
    AT(strstr(json, "\"color_role\": \"linear_color\"") != NULL);
    AT(strstr(json, "\"color_role\": \"srgb_color\"") == NULL);
    dvz_frame_plan_json_destroy(json);

    _scene_query_scratch_destroy(&scratch);
    dvz_scene_destroy(scene);
    return 0;
}


int test_scene_image_query_linear_color_sample_not_decoded(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_SAMPLE);
    vec3 positions[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    DvzColor pixels[16] = {0};
    for (uint32_t i = 0; i < 16; i++)
        pixels[i] = dvz_color_rgba(128, 128, 128, 255);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_COLOR,
                   .color_role = DVZ_COLOR_ROLE_LINEAR_COLOR,
                   .width = 4,
                   .height = 4,
                   .depth = 1,
               });
    ANN(field);
    AT(dvz_sampled_field_set_data(
        field,
        &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
            .data = pixels,
            .bytes_per_row = 4 * sizeof(DvzColor),
            .rows_per_image = 4,
        }) == DVZ_OK);
    AT(dvz_visual_set_data(image, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(dvz_visual_set_field(image, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
               .request_id = 3502,
               .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 3502);
    AT(query.hit);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_IMAGE);
    AT(query.resolved_target == DVZ_SCENE_TARGET_SAMPLE);
    AT(query.value_kind == DVZ_QUERY_VALUE_VEC4);
    AC(query.vector[0], 128.0 / 255.0, 1e-3);
    AC(query.vector[1], 128.0 / 255.0, 1e-3);
    AC(query.vector[2], 128.0 / 255.0, 1e-3);
    AT(query.vector[0] > 0.45);
    AT(query.vector[0] < 0.55);
    AT(query.has_display_rgba);
    const DvzColor display = dvz_color_from_linear(dvz_colorf(
        (float)query.vector[0], (float)query.vector[1], (float)query.vector[2],
        (float)query.vector[3]));
    AC(query.display_rgba[0], display.r / 255.0, 1e-3);
    AC(query.display_rgba[1], display.g / 255.0, 1e-3);
    AC(query.display_rgba[2], display.b / 255.0, 1e-3);
    AT(query.display_rgba[0] > query.vector[0]);
    AT(strcmp(query.label, "linear_rgba") == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure generated image-rectangle sample queries use image geometry in the DRP2 stream.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_image_query_generated_rect_samples_position(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_PIXEL);
    vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
    vec2 extent[1] = {{1.0f, 1.0f}};
    vec2 anchor[1] = {{0.0f, 0.0f}};
    uint8_t pixels[8 * 8 * 4] = {0};
    for (uint32_t y = 0; y < 8; y++)
    {
        for (uint32_t x = 0; x < 8; x++)
        {
            uint32_t i = 4u * (y * 8u + x);
            if (x < 4)
                pixels[i + 0] = 255;
            else
                pixels[i + 2] = 255;
            pixels[i + 3] = 255;
        }
    }
    AT(dvz_visual_set_data(image, "position", position, 1) == 0);
    AT(dvz_visual_set_data(image, "extent", extent, 1) == 0);
    AT(dvz_visual_set_data(image, "anchor", anchor, 1) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 8, 8, 8u * 8u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 44.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 135, .target = DVZ_SCENE_TARGET_PIXEL}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 135);
    AT(query.hit);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_IMAGE);
    AT(query.resolved_target == DVZ_SCENE_TARGET_PIXEL);
    AT(query.value_kind == DVZ_QUERY_VALUE_VEC4);
    AT(query.vector[0] < 0.2);
    AT(query.vector[2] > 0.8);
    AT(query.vector[3] > 0.9);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure image pixel queries apply the same panzoom transform as rendered images.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_image_query_panzoom_samples_transformed_position(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzController* controller = dvz_panzoom(scene, NULL);
    ANN(controller);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);
    DvzPanzoom* panzoom = dvz_controller_panzoom(controller);
    ANN(panzoom);
    dvz_panzoom_zoom(panzoom, (vec2){2.0f, 2.0f});
    dvz_panzoom_pan(panzoom, (vec2){0.0f, 0.2f});

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_PIXEL);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[8 * 8 * 4] = {0};
    for (uint32_t y = 0; y < 8; y++)
    {
        for (uint32_t x = 0; x < 8; x++)
        {
            uint32_t i = 4u * (y * 8u + x);
            if (y < 4)
                pixels[i + 0] = 255;
            else
                pixels[i + 2] = 255;
            pixels[i + 3] = 255;
        }
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 8, 8, 8u * 8u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    for (uint64_t request_id = 140; request_id <= 141; request_id++)
    {
        AT(dvz_panel_query_px(
               panel, 32.0, 16.0,
               &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id, .target = DVZ_SCENE_TARGET_PIXEL}) ==
           0);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

        DvzQueryResult query = {0};
        AT(dvz_scene_poll_query(scene, &query));
        AT(query.request_id == request_id);
        AT(query.hit);
        AT(query.status == DVZ_QUERY_STATUS_HIT);
        AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_IMAGE);
        AT(query.resolved_target == DVZ_SCENE_TARGET_PIXEL);
        AT(query.value_kind == DVZ_QUERY_VALUE_VEC4);
        AT(query.vector[0] < 0.2);
        AT(query.vector[2] > 0.8);
        AT(query.vector[3] > 0.9);
        AT(!dvz_scene_poll_query(scene, &query));
    }

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure repeated image queries reuse the retained scene request executor.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_image_query_reuses_retained_request_executor(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_SAMPLE);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4] = {0};
    for (uint32_t i = 0; i < 16; i++)
    {
        pixels[4 * i + 0] = 64;
        pixels[4 * i + 1] = 128;
        pixels[4 * i + 2] = 255;
        pixels[4 * i + 3] = 255;
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 601, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(scene->query_executor.runtime_create_count == 1);
    AT(scene->query_executor.emitter_create_count == 1);
    AT(scene->query_executor.query_static_cache_upload_count == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 601);
    AT(query.hit);
    AT(!dvz_scene_poll_query(scene, &query));

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 602, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(scene->query_executor.runtime_create_count == 1);
    AT(scene->query_executor.emitter_create_count == 1);
    AT(scene->query_executor.query_static_cache_upload_count == 1);

    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 602);
    AT(query.hit);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure image sample queries fail explicitly when GPU readback fails.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_image_sample_query_readback_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    scene->test.force_readback_download_failure = true;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_SAMPLE);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4] = {0};
    for (uint32_t i = 0; i < 16; i++)
    {
        pixels[4 * i + 1] = 255;
        pixels[4 * i + 3] = 255;
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 36, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 36);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_READBACK_FAILED);
    AT(query.visual_id == _scene_visual_public_id(scene, image));
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_IMAGE);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native item queries miss without falling back to a legacy identity adapter.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_point_query_misses_empty_pixel(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* points = dvz_point(scene, 0);
    ANN(points);
    dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor color[1] = {{255, 255, 255, 255}};
    float size[1] = {8.0f};
    AT(dvz_visual_set_data(points, "position", position, 1) == 0);
    AT(dvz_visual_set_data(points, "color", color, 1) == 0);
    AT(dvz_visual_set_data(points, "size", size, 1) == 0);
    AT(dvz_panel_add_visual(panel, points, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 2.0, 2.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 34, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 34);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_MISS);
    AT(query.visual_id == _scene_visual_public_id(scene, points));
    AT(!dvz_scene_poll_query(scene, &query));

    // Recentring the sample puts the disc center outside the top-left clip planes.
    // The two axial samples still hit, but the diagonal is beyond the circular edge.
    const double samples[3][2] = {{35, 32}, {32, 35}, {35.5, 35.5}};
    for (uint32_t i = 0; i < 3; i++)
    {
        DvzQueryRequest request = {
            DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
            .request_id = 35 + i,
            .target = DVZ_SCENE_TARGET_ITEM};
        AT(dvz_panel_query_px(panel, samples[i][0], samples[i][1], &request) == DVZ_OK);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
        AT(dvz_scene_poll_query(scene, &query));
        AT(query.request_id == request.request_id);
        AT(query.hit == (i < 2));
        AT(query.status == (i < 2 ? DVZ_QUERY_STATUS_HIT : DVZ_QUERY_STATUS_MISS));
    }

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Verify ranged point queries report global logical item ids.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_point_query_item_range_global_identity(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* points = dvz_point(scene, 0);
    ANN(points);
    dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 position[3] = {{-0.6f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.6f, 0.0f, 0.0f}};
    DvzColor color[3] = {
        {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255},
    };
    float size[3] = {10.0f, 18.0f, 10.0f};
    AT(dvz_visual_set_data(points, "position", position, 3) == 0);
    AT(dvz_visual_set_data(points, "color", color, 3) == 0);
    AT(dvz_visual_set_data(points, "size", size, 3) == 0);
    AT(dvz_visual_set_item_range(points, 1, 1) == 0);
    AT(dvz_panel_add_visual(panel, points, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 134, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 134);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_POINT);
    AT(query.item_id == 1);
    AT(query.resolved_id == 1);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_scene_pixel_query_accepts_square_corner(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* pixel = dvz_pixel(scene, 0);
    ANN(pixel);
    dvz_visual_set_query_capabilities(pixel, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 pixel_pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor pixel_color[1] = {{255, 255, 255, 255}};
    float pixel_size_px[1] = {24.0f};
    AT(dvz_visual_set_data(pixel, "position", pixel_pos, 1) == 0);
    AT(dvz_visual_set_data(pixel, "color", pixel_color, 1) == 0);
    AT(dvz_visual_set_data(pixel, "size", pixel_size_px, 1) == 0);
    AT(dvz_panel_add_visual(panel, pixel, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 42.0, 42.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 52, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 52);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_PIXEL);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 0);
    AT(query.item_id == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


int test_scene_pixel_query_preserves_vertical_item_orientation(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzVisual* pixel = dvz_pixel(scene, 0);
    ANN(pixel);
    dvz_visual_set_query_capabilities(pixel, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 pixel_pos[2] = {
        {0.0f, -0.50f, 0.0f},
        {0.0f, +0.50f, 0.0f},
    };
    DvzColor pixel_color[2] = {
        {255, 255, 255, 255},
        {255, 255, 255, 255},
    };
    float pixel_size_px[2] = {14.0f, 14.0f};
    AT(dvz_visual_set_data(pixel, "position", pixel_pos, 2) == 0);
    AT(dvz_visual_set_data(pixel, "color", pixel_color, 2) == 0);
    AT(dvz_visual_set_data(pixel, "size", pixel_size_px, 2) == 0);
    AT(dvz_panel_add_visual(panel, pixel, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 16.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 53, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_panel_query_px(
           panel, 32.0, 48.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 54, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 2);

    DvzQueryResult top = {0};
    DvzQueryResult bottom = {0};
    AT(dvz_scene_poll_query(scene, &top));
    AT(dvz_scene_poll_query(scene, &bottom));
    AT(top.request_id == 53);
    AT(bottom.request_id == 54);
    AT(top.hit);
    AT(bottom.hit);
    AT(top.visual_family == DVZ_SCENE_VISUAL_FAMILY_PIXEL);
    AT(bottom.visual_family == DVZ_SCENE_VISUAL_FAMILY_PIXEL);
    AT(top.resolved_id == 1);
    AT(bottom.resolved_id == 0);
    AT(!dvz_scene_poll_query(scene, &bottom));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_scene_marker_query_accepts_bbox_corner(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* marker = dvz_marker(scene, 0);
    ANN(marker);
    dvz_visual_set_query_capabilities(marker, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 marker_pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor marker_color[1] = {{255, 255, 255, 255}};
    float marker_size[1] = {24.0f};
    float marker_angle[1] = {0.0f};
    uint32_t marker_shape[1] = {DVZ_MARKER_SHAPE_DISC};
    AT(dvz_visual_set_data(marker, "position", marker_pos, 1) == 0);
    AT(dvz_visual_set_data(marker, "color", marker_color, 1) == 0);
    AT(dvz_visual_set_data(marker, "size", marker_size, 1) == 0);
    AT(dvz_visual_set_data(marker, "angle", marker_angle, 1) == 0);
    AT(dvz_visual_set_data(marker, "shape", marker_shape, 1) == 0);
    AT(dvz_panel_add_visual(panel, marker, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 42.0, 42.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 54, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 54);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_MARKER);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 0);
    AT(query.item_id == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


int test_scene_marker_query_preserves_vertical_item_orientation(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzController* controller = dvz_panzoom(scene, NULL);
    ANN(controller);
    AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY) == 0);

    DvzVisual* marker = dvz_marker(scene, 0);
    ANN(marker);
    dvz_visual_set_query_capabilities(marker, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 marker_pos[2] = {
        {0.0f, -0.50f, 0.0f},
        {0.0f, +0.50f, 0.0f},
    };
    DvzColor marker_color[2] = {
        {255, 255, 255, 255},
        {255, 255, 255, 255},
    };
    float marker_size[2] = {14.0f, 14.0f};
    float marker_angle[2] = {0.0f, 0.0f};
    uint32_t marker_shape[2] = {DVZ_MARKER_SHAPE_DISC, DVZ_MARKER_SHAPE_DISC};
    AT(dvz_visual_set_data(marker, "position", marker_pos, 2) == 0);
    AT(dvz_visual_set_data(marker, "color", marker_color, 2) == 0);
    AT(dvz_visual_set_data(marker, "size", marker_size, 2) == 0);
    AT(dvz_visual_set_data(marker, "angle", marker_angle, 2) == 0);
    AT(dvz_visual_set_data(marker, "shape", marker_shape, 2) == 0);
    AT(dvz_panel_add_visual(panel, marker, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 16.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 55,
                              .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_panel_query_px(
           panel, 32.0, 48.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 56,
                              .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 2);

    DvzQueryResult top = {0};
    DvzQueryResult bottom = {0};
    AT(dvz_scene_poll_query(scene, &top));
    AT(dvz_scene_poll_query(scene, &bottom));
    AT(top.request_id == 55);
    AT(bottom.request_id == 56);
    AT(top.hit);
    AT(bottom.hit);
    AT(top.visual_family == DVZ_SCENE_VISUAL_FAMILY_MARKER);
    AT(bottom.visual_family == DVZ_SCENE_VISUAL_FAMILY_MARKER);
    AT(top.resolved_id == 1);
    AT(bottom.resolved_id == 0);
    AT(!dvz_scene_poll_query(scene, &bottom));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_scene_sphere_query_resolves_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* sphere = dvz_sphere(scene, 0);
    ANN(sphere);
    dvz_visual_set_query_capabilities(sphere, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 positions[2] = {
        {-0.5f, 0.0f, 0.0f},
        {0.0f, 0.0f, 0.0f},
    };
    DvzColor colors[2] = {
        {255, 0, 0, 255},
        {0, 255, 0, 255},
    };
    float radii[2] = {0.2f, 0.25f};
    DvzVisualDataUpdate sphere_updates[] = {
        {.attr_name = "position", .data = positions, .item_count = 2},
        {.attr_name = "color", .data = colors, .item_count = 2},
        {.attr_name = "radius", .data = radii, .item_count = 2},
    };
    AT(dvz_visual_set_data_many(sphere, sphere_updates, 3) == 0);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 61, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 61);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_id == _scene_visual_public_id(scene, sphere));
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_SPHERE);
    AT(query.raw_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.raw_id == 1);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 1);
    AT(query.item_id == 1);
    // Q1: a hit on a DATA attachment of a 2D panel carries the inverse of the query pixel; on this
    // pixel-aligned plot it equals dvz_panel_position_to_data up to float64 rounding.
    AT(query.has_data_position);
    double expected_data[2] = {0};
    AT(dvz_panel_position_to_data(
        panel, DVZ_PANEL_COORD_PANEL_PX, (const double[2]){32.0, 32.0}, expected_data));
    for (uint32_t k = 0; k < 2; k++)
        AT(fabs(query.data_position[k] - expected_data[k]) <=
           1e-12 * fmax(1.0, fabs(expected_data[k])));
    AT(query.data_position[2] == 0.0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Check sphere surface hits against camera clipping and constant clip-XY offsets.
 *
 * @param suite active test suite
 * @param item active test item
 * @return zero on success
 */
int test_scene_sphere_query_camera_clip_surface(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true,
        .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    const struct
    {
        float near_plane;
        float far_plane;
        bool shifted_pole;
        uint32_t expected;
    } cases[] = {
        {.near_plane = .1f, .far_plane = 10, .expected = 1},
        // The center is outside the far plane, but the front surface remains visible.
        {.near_plane = .1f, .far_plane = 1.5f, .expected = 1},
        {.near_plane = .1f, .far_plane = .5f, .expected = 0},
        // Front-surface policy: clipping the near intersection does not expose the back.
        {.near_plane = 1.5f, .far_plane = 10, .expected = 0},
        {.near_plane = .1f, .far_plane = 10, .shifted_pole = true, .expected = 1},
    };
    for (uint32_t c = 0; c < DVZ_ARRAY_COUNT(cases); c++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 256, 256, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        DvzCameraDesc camera = dvz_camera_desc();
        camera.view.eye[0] = camera.view.eye[1] = 0;
        camera.view.eye[2] = 3;
        camera.view.target[0] = camera.view.target[1] = camera.view.target[2] = 0;
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        AT(dvz_camera_set_perspective_bounds(
               dvz_panel_camera(panel), -.07f, .07f, -.07f, .07f,
               cases[c].near_plane, cases[c].far_plane) == DVZ_OK);
        DvzVisual* sphere = dvz_sphere(scene, 0);
        vec3 position = {cases[c].shifted_pole ? -.4f : 0, 0,
                         cases[c].shifted_pole ? -2 : 1};
        const float radius = cases[c].shifted_pole ? .2f : 1;
        DvzColor color = {255, 0, 0, 255};
        AT(dvz_visual_set_data(sphere, "position", &position, 1) == DVZ_OK);
        AT(dvz_visual_set_data(sphere, "radius", &radius, 1) == DVZ_OK);
        AT(dvz_visual_set_data(sphere, "color", &color, 1) == DVZ_OK);
        dvz_visual_set_query_capabilities(sphere, DVZ_QUERY_CAPABILITY_ITEM);
        AT(dvz_panel_add_visual(panel, sphere, NULL) == DVZ_OK);
        AT(_scene_figure_resolve_layouts(figure));
        DvzQueryRequest request = {
            DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 1,
            .target = DVZ_SCENE_TARGET_ITEM};
        AT(dvz_panel_query_px(panel, 128, 128, &request) == DVZ_OK);
        DvzDrp2RuntimeConfig config =
            dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
        DvzSceneRequestExecutor executor = {0};
        executor.runtime = dvz_drp2_runtime_vklite(&config);
        executor.emitter = dvz_frame_plan_emitter();
        ANN(executor.runtime);
        ANN(executor.emitter);
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        caps.shader_format_glsl = true;
        DvzSceneQueryBuildContext context = {
            .figure = figure, .panel = panel, .visual = sphere, .executor = &executor,
            .pending = &scene->pending_queries[0], .caps = &caps,
            .profile = DVZ_QUERY_PROFILE_U32_R32, .request_ndc = {0, 0}};
        DvzSceneQueryPlan query = {0};
        AT(_dvz_scene_query_sphere_ops()->build(&context, &query));
        if (cases[c].shifted_pole)
        {
            // Valid canonical projection with its pole at view x=-0.4. The sphere is
            // centered on that pole's forward ray. A ray from the view origin misses it.
            uint32_t changed = 0;
            DvzFramePlan* plan = query.scratch.plan;
            for (uint32_t n = 0; n < plan->count; n++)
            {
                DvzFramePlanNode* node = &plan->nodes[n];
                if (node->type != DVZ_FRAME_PLAN_NODE_RENDER)
                    continue;
                for (uint32_t v = 0; v < node->u.render.visual_count; v++)
                {
                    DvzMVP* mvp = node->u.render.visual_has_mvp[v]
                        ? &node->u.render.visual_mvp[v] : &node->u.render.apply_mvp;
                    mvp->proj[3][0] += .4f * mvp->proj[0][0];
                    changed++;
                }
            }
            AT(changed == 1);
        }
        uint32_t token = UINT32_MAX;
        bool executed = false;
        AT(_dvz_scene_query_execute_readback(
            scene, &executor, &caps, query.scratch.plan,
            query.target_width, query.target_height, query.format,
            (uint8_t*)&token, sizeof(token), &executed));
        AT(executed);
        AT(token == cases[c].expected);
        _scene_query_scratch_destroy(&query.scratch);
        _scene_request_executor_destroy(&executor);
        dvz_scene_destroy(scene);
    }
    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


int test_scene_sphere_query_resolves_camera_arcball_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 160, 120, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzCameraDesc camera_desc = dvz_camera_desc();
    camera_desc.view.eye[0] = -0.25f;
    camera_desc.view.eye[1] = +2.0f;
    camera_desc.view.eye[2] = +4.0f;
    camera_desc.view.target[0] = 0.0f;
    camera_desc.view.target[1] = 0.0f;
    camera_desc.view.target[2] = 0.0f;
    camera_desc.view.up[0] = 0.0f;
    camera_desc.view.up[1] = 1.0f;
    camera_desc.view.up[2] = 0.0f;
    camera_desc.projection.fov_y = 0.66f;
    camera_desc.projection.near_clip = 0.05f;
    camera_desc.projection.far_clip = 100.0f;
    AT(dvz_panel_set_camera_desc(panel, &camera_desc) == 0);

    DvzController* arcball_controller = dvz_arcball(scene, NULL);
    ANN(arcball_controller);
    DvzArcball* arcball = dvz_controller_arcball(arcball_controller);
    ANN(arcball);
    AT(dvz_panel_bind_controller(panel, arcball_controller, DVZ_DIM_MASK_XYZ) == 0);
    dvz_arcball_initial(arcball, (vec3){+0.56f, -0.16f, +0.24f});

    DvzVisual* sphere = dvz_sphere(scene, DVZ_SPHERE_FLAGS_LIGHTING);
    ANN(sphere);
    dvz_visual_set_query_capabilities(sphere, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_sphere_set_mode(sphere, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) == 0);
    vec3 positions[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor colors[1] = {{255, 0, 0, 255}};
    float radii[1] = {0.25f};
    DvzVisualDataUpdate sphere_updates[] = {
        {.attr_name = "position", .data = positions, .item_count = 1},
        {.attr_name = "color", .data = colors, .item_count = 1},
        {.attr_name = "radius", .data = radii, .item_count = 1},
    };
    AT(dvz_visual_set_data_many(sphere, sphere_updates, 3) == 0);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == 0);

    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);
    double query_x = 0.0;
    double query_y = 0.0;
    AT(_test_query_project_visible(&mvp, positions[0], figure->width, figure->height, &query_x, &query_y));

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, query_x, query_y,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 62, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 62);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_SPHERE);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


int test_scene_sphere_query_preserves_camera_arcball_y_orientation(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 160, 120, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);

    DvzCameraDesc camera_desc = dvz_camera_desc();
    camera_desc.view.eye[0] = -0.25f;
    camera_desc.view.eye[1] = +2.0f;
    camera_desc.view.eye[2] = +4.0f;
    camera_desc.view.target[0] = 0.0f;
    camera_desc.view.target[1] = 0.0f;
    camera_desc.view.target[2] = 0.0f;
    camera_desc.view.up[0] = 0.0f;
    camera_desc.view.up[1] = 1.0f;
    camera_desc.view.up[2] = 0.0f;
    camera_desc.projection.fov_y = 0.66f;
    camera_desc.projection.near_clip = 0.05f;
    camera_desc.projection.far_clip = 100.0f;
    AT(dvz_panel_set_camera_desc(panel, &camera_desc) == 0);

    DvzController* arcball_controller = dvz_arcball(scene, NULL);
    ANN(arcball_controller);
    DvzArcball* arcball = dvz_controller_arcball(arcball_controller);
    ANN(arcball);
    AT(dvz_panel_bind_controller(panel, arcball_controller, DVZ_DIM_MASK_XYZ) == 0);
    dvz_arcball_initial(arcball, (vec3){+0.56f, -0.16f, +0.24f});

    DvzVisual* sphere = dvz_sphere(scene, DVZ_SPHERE_FLAGS_LIGHTING);
    ANN(sphere);
    dvz_visual_set_query_capabilities(sphere, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_sphere_set_mode(sphere, DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) == 0);
    vec3 positions[2] = {
        {0.0f, -0.45f, 0.0f},
        {0.0f, +0.45f, 0.0f},
    };
    DvzColor colors[2] = {
        {255, 0, 0, 255},
        {0, 255, 0, 255},
    };
    float radii[2] = {0.18f, 0.18f};
    DvzVisualDataUpdate sphere_updates[] = {
        {.attr_name = "position", .data = positions, .item_count = 2},
        {.attr_name = "color", .data = colors, .item_count = 2},
        {.attr_name = "radius", .data = radii, .item_count = 2},
    };
    AT(dvz_visual_set_data_many(sphere, sphere_updates, 3) == 0);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == 0);

    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);
    double query_x0 = 0.0;
    double query_y0 = 0.0;
    double query_x1 = 0.0;
    double query_y1 = 0.0;
    AT(_test_query_project_visible(&mvp, positions[0], figure->width, figure->height, &query_x0, &query_y0));
    AT(_test_query_project_visible(&mvp, positions[1], figure->width, figure->height, &query_x1, &query_y1));
    AT(fabs(query_y0 - query_y1) > 4.0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, query_x0, query_y0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 63, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_panel_query_px(
           panel, query_x1, query_y1,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 64, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 2);

    DvzQueryResult lower = {0};
    DvzQueryResult upper = {0};
    AT(dvz_scene_poll_query(scene, &lower));
    AT(dvz_scene_poll_query(scene, &upper));
    AT(lower.hit);
    AT(upper.hit);
    AT(lower.request_id == 63);
    AT(upper.request_id == 64);
    AT(lower.visual_family == DVZ_SCENE_VISUAL_FAMILY_SPHERE);
    AT(upper.visual_family == DVZ_SCENE_VISUAL_FAMILY_SPHERE);
    AT(lower.resolved_id == 0);
    AT(upper.resolved_id == 1);
    AT(!dvz_scene_poll_query(scene, &upper));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Ensure native instanced mesh queries resolve instance identity.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_mesh_query_resolves_instance_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* mesh = dvz_mesh(scene, 0);
    ANN(mesh);
    dvz_visual_set_query_capabilities(
        mesh, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE);
    vec3 mesh_pos[4] = {
        {-0.25f, -0.45f, 0.0f},
        {-0.25f, 0.45f, 0.0f},
        {0.25f, -0.45f, 0.0f},
        {0.25f, 0.45f, 0.0f},
    };
    DvzColor mesh_colors[4] = {
        {255, 255, 255, 255},
        {255, 255, 255, 255},
        {255, 255, 255, 255},
        {255, 255, 255, 255},
    };
    float transforms[2][16] = {
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.45f, 0, 0, 1},
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, +0.45f, 0, 0, 1},
    };
    DvzIndex mesh_indices[6] = {0, 1, 2, 2, 1, 3};
    DvzSceneBuffer* index_buffer = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX,
                   .stride = sizeof(DvzIndex),
               });
    ANN(index_buffer);
    AT(dvz_scene_buffer_set_data(index_buffer, mesh_indices, sizeof(mesh_indices)) == DVZ_OK);
    DvzVisualDataUpdate mesh_updates[] = {
        {.attr_name = "position", .data = mesh_pos, .item_count = 4},
        {.attr_name = "color", .data = mesh_colors, .item_count = 4},
        {.attr_name = "instance_transform", .data = transforms, .item_count = 2},
    };
    AT(dvz_visual_set_data_many(mesh, mesh_updates, 3) == 0);
    AT(dvz_visual_set_buffer(mesh, "index", index_buffer) == DVZ_OK);
    DvzLinkChannel* channel = dvz_link_channel(scene, "mesh-faces-instanced");
    ANN(channel);
    uint64_t face_keys[2] = {88, 99};
    AT(dvz_visual_set_target_link_keys(
           mesh, DVZ_SCENE_TARGET_FACE, channel, face_keys, 2) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 84, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 84);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_MESH);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 1);
    AT(query.item_id == 1);
    AT(!dvz_scene_poll_query(scene, &query));

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 85,
                              .target = DVZ_SCENE_TARGET_FACE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 85);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_MESH);
    AT(query.resolved_target == DVZ_SCENE_TARGET_FACE);
    AT(query.resolved_id == 1);
    AT(query.face_id == 1);
    AT(query.primitive_id == 1);
    AT(query.link_key == 99);
    AT(query.link_channel == dvz_link_channel_id(channel));
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_scene_segment_query_resolves_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* segment = dvz_segment(scene, 0);
    ANN(segment);
    dvz_visual_set_query_capabilities(segment, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 segment_start[2] = {
        {-0.75f, -0.5f, 0.0f},
        {-0.75f, 0.0f, 0.0f},
    };
    vec3 segment_end[2] = {
        {0.75f, -0.5f, 0.0f},
        {0.75f, 0.0f, 0.0f},
    };
    DvzColor segment_color[2] = {
        {255, 255, 255, 255},
        {255, 255, 255, 255},
    };
    float segment_width[2] = {12.0f, 12.0f};
    AT(dvz_visual_set_data(segment, "position_start", segment_start, 2) == 0);
    AT(dvz_visual_set_data(segment, "position_end", segment_end, 2) == 0);
    AT(dvz_visual_set_data(segment, "color", segment_color, 2) == 0);
    AT(dvz_visual_set_data(segment, "line_width", segment_width, 2) == 0);
    AT(dvz_segment_set_caps(segment, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == 0);
    AT(dvz_panel_add_visual(panel, segment, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 71, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 71);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_SEGMENT);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 1);
    AT(query.item_id == 1);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Query the first, middle and last of 70001 segments with one storage window size.
 *
 * Only items 0, 35000 and 70000 are visible, on three rows. Item 69999 lies on the middle row,
 * above item 35000 in draw order, but its alpha is zero: it draws nothing, so it must not take
 * the identity of the pixel.
 *
 * @param runtime the DRP2 runtime
 * @param window_items storage window size, or 0 for the production window
 * @return 0 on success
 */
static int _test_segment_query_pulled_ids_run(DvzDrp2Runtime* runtime, uint32_t window_items)
{
    const uint32_t count = 70001;
    const uint32_t visible[3] = {0, 35000, 70000};
    const uint32_t decoy = 69999;
    // Panel-pixel rows (top-left origin) of the visible items: NDC y 0.5, 0 and -0.5.
    const double query_rows[3] = {16.0, 32.0, 48.0};
    const float visible_y[3] = {0.5f, 0.0f, -0.5f};
    vec3* start = (vec3*)dvz_calloc(count, sizeof(vec3));
    vec3* end = (vec3*)dvz_calloc(count, sizeof(vec3));
    DvzColor* color = (DvzColor*)dvz_calloc(count, sizeof(DvzColor));
    float* width = (float*)dvz_calloc(count, sizeof(float));
    ANN(start);
    ANN(end);
    ANN(color);
    ANN(width);
    for (uint32_t i = 0; i < count; i++)
    {
        // Hidden items sit far outside the view.
        start[i][0] = 5.0f;
        end[i][0] = 5.5f;
        color[i] = (DvzColor){255, 255, 255, 255};
        width[i] = 2.0f;
    }
    for (uint32_t k = 0; k < 3; k++)
    {
        uint32_t i = visible[k];
        start[i][0] = -0.75f;
        start[i][1] = visible_y[k];
        end[i][0] = 0.75f;
        end[i][1] = visible_y[k];
        width[i] = 8.0f;
    }
    // A transparent decoy over the middle item.
    start[decoy][0] = -0.75f;
    end[decoy][0] = 0.75f;
    width[decoy] = 12.0f;
    color[decoy] = (DvzColor){255, 0, 0, 0};

    DvzScene* scene = dvz_scene();
    ANN(scene);
    scene->test.storage_window_items = window_items;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel =
        dvz_panel(figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);
    DvzVisual* segment = dvz_segment(scene, 0);
    ANN(segment);
    dvz_visual_set_query_capabilities(segment, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_visual_set_data(segment, "position_start", start, count) == 0);
    AT(dvz_visual_set_data(segment, "position_end", end, count) == 0);
    AT(dvz_visual_set_data(segment, "color", color, count) == 0);
    AT(dvz_visual_set_data(segment, "line_width", width, count) == 0);
    AT(dvz_segment_set_caps(segment, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == 0);
    AT(dvz_panel_add_visual(panel, segment, NULL) == 0);
    dvz_free(start);
    dvz_free(end);
    dvz_free(color);
    dvz_free(width);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    for (uint32_t k = 0; k < 3; k++)
    {
        AT(dvz_panel_query_px(
               panel, 32.0, query_rows[k],
               &(DvzQueryRequest){
                   DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 80 + k,
                   .target = DVZ_SCENE_TARGET_ITEM}) == 0);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
        DvzQueryResult query = {0};
        AT(dvz_scene_poll_query(scene, &query));
        AT(query.request_id == 80 + k);
        AT(query.hit);
        AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_SEGMENT);
        AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
        AT(query.item_id == visible[k]);
        AT(!dvz_scene_poll_query(scene, &query));
    }

    // A gap between rows hits nothing.
    AT(dvz_panel_query_px(
           panel, 32.0, 24.0,
           &(DvzQueryRequest){
               DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 90,
               .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    DvzQueryResult miss = {0};
    AT(dvz_scene_poll_query(scene, &miss));
    AT(miss.request_id == 90);
    AT(!miss.hit);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure pulled segment queries resolve first, middle and last items beyond 16 bits.
 *
 * Each query must return the authored row, so a window offset applied twice, a window-local ID,
 * a per-vertex ID replica, a 16-bit truncation or a transparent item taking the pixel would
 * resolve the wrong item or miss. The production window holds every item; a 64-item window
 * puts the three visible items in windows 0, 546 and 1093.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_segment_query_pulled_high_ids(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    int rc = _test_segment_query_pulled_ids_run(runtime, 0);
    if (rc == 0)
        rc = _test_segment_query_pulled_ids_run(runtime, 64);

    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return rc;
}



/**
 * Ensure native path queries resolve stroked segment identity.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_query_resolves_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 path_position[3] = {
        {-0.75f, 0.0f, 0.0f},
        {0.0f, 0.0f, 0.0f},
        {0.75f, 0.0f, 0.0f},
    };
    DvzColor path_color[3] = {
        {255, 255, 255, 255},
        {255, 255, 255, 255},
        {255, 255, 255, 255},
    };
    float path_width[3] = {12.0f, 12.0f, 12.0f};
    AT(dvz_visual_set_data(path, "position", path_position, 3) == 0);
    AT(dvz_visual_set_data(path, "color", path_color, 3) == 0);
    AT(dvz_visual_set_data(path, "line_width", path_width, 3) == 0);
    AT(dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == 0);
    AT(dvz_path_set_join(path, DVZ_PATH_JOIN_MITER, 4.0f) == 0);
    AT(dvz_panel_add_visual(panel, path, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 73, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 73);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_PATH);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 1);
    AT(query.item_id == 1);
    AT(!dvz_scene_poll_query(scene, &query));

    // A 28px start disk crosses the first 24px segment and must also mask the
    // second segment. Overlapping disks erase short paths; zero restores them.
    const float radii[][2] = {{28, 0}, {28, 0}, {0, 20}, {30, 30}, {0, 0}};
    const double samples[] = {32, 44, 48, 32, 32};
    const bool hits[] = {false, true, false, false, true};
    for (uint32_t i = 0; i < 5; i++)
    {
        AT(dvz_path_set_endpoint_gaps(path, radii[i][0], radii[i][1]) == DVZ_OK);
        DvzQueryRequest request = {
            DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 80 + i,
            .target = DVZ_SCENE_TARGET_ITEM};
        AT(dvz_panel_query_px(panel, samples[i], 32, &request) == DVZ_OK);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
        AT(dvz_scene_poll_query(scene, &query));
        AT(query.request_id == 80 + i);
        if (query.hit != hits[i])
            log_warn("endpoint gap query %u x=%g start=%g end=%g hit=%d expected=%d status=%d",
                     i, samples[i], radii[i][0], radii[i][1], query.hit, hits[i], query.status);
        AT(query.hit == hits[i]);
    }


    // Queries use logical panel pixels even at a device scale of two. User
    // scale affects gaps; panel offset must not enter endpoint distances.
    figure->device_scale_x = 2;
    figure->device_scale_y = 2;
    panel->desc.x = 0.25f;
    panel->desc.y = 0.25f;
    panel->desc.width = 0.5f;
    panel->desc.height = 0.5f;
    const float users[] = {1, 2, 1};
    const float gap[] = {10, 10, 10};
    const double sample_x[] = {16, 16, 24};
    const bool scaled_hits[] = {true, false, true};
    for (uint32_t i = 0; i < 3; i++)
    {
        figure->user_scale = users[i];
        AT(dvz_path_set_endpoint_gaps(path, gap[i], 0) == DVZ_OK);
        DvzQueryRequest request = {
            DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 90 + i,
            .target = DVZ_SCENE_TARGET_ITEM};
        AT(dvz_panel_query_px(panel, sample_x[i], 16, &request) == DVZ_OK);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
        AT(dvz_scene_poll_query(scene, &query));
        if (query.hit != scaled_hits[i])
            log_warn("scaled gap query %u user=%g hit=%d status=%d",
                     i, users[i], query.hit, query.status);
        AT(query.hit == scaled_hits[i]);
    }
    figure->device_scale_x = figure->device_scale_y = figure->user_scale = 1;
    panel->desc = (DvzPanelDesc){0, 0, 1, 1};
    // A near/far-clipped authored endpoint must not erase the visible remainder.
    const float hidden_depths[] = {-2, 2};
    for (uint32_t i = 0; i < 2; i++)
    {
        path_position[0][2] = hidden_depths[i];
        AT(dvz_visual_set_data(path, "position", path_position, 3) == DVZ_OK);
        AT(dvz_path_set_endpoint_gaps(path, 100, 0) == DVZ_OK);
        DvzQueryRequest request = {
            DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 95 + i,
            .target = DVZ_SCENE_TARGET_ITEM};
        AT(dvz_panel_query_px(panel, 48, 32, &request) == DVZ_OK);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
        AT(dvz_scene_poll_query(scene, &query));
        AT(query.hit);
    }

    // Two paths use composed picking. A shared width change must affect coverage without
    // re-uploading other geometry. A varying width must take the full rebuild path.
    path_position[0][2] = 0;
    AT(dvz_visual_set_data(path, "position", path_position, 3) == DVZ_OK);
    AT(dvz_path_set_endpoint_gaps(path, 0, 0) == DVZ_OK);
    DvzVisual* second = dvz_path(scene, 0);
    dvz_visual_set_query_capabilities(second, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 other_pos[3] = {{-0.75f, 0.75f, 0}, {0, 0.75f, 0}, {0.75f, 0.75f, 0}};
    AT(dvz_visual_set_data(second, "position", other_pos, 3) == DVZ_OK);
    AT(dvz_visual_set_data(second, "color", path_color, 3) == DVZ_OK);
    AT(dvz_visual_set_data(second, "line_width", path_width, 3) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, second, NULL) == DVZ_OK);
    _dvz_scene_query_timing_enable(scene, true);
    DvzQueryRequest repeated = dvz_query_request();
    repeated.target = DVZ_SCENE_TARGET_ITEM;
    const float widths[][3] = {{2, 2, 2}, {12, 12, 14}, {12, 12, 12}};
    for (uint32_t i = 0; i < 6; i++)
    {
        if (i >= 2 && i <= 4)
            AT(dvz_visual_set_data(path, "line_width", widths[i - 2], 3) == DVZ_OK);
        if (i == 5)
            AT(dvz_path_set_endpoint_gaps(path, 0, 20) == DVZ_OK);
        AT(dvz_panel_query_now_px(panel, runtime, 48, 36, &repeated, &query) == DVZ_OK);
        AT(query.hit == (i != 2 && i != 5));
        if (query.hit)
            AT(query.visual_id == _scene_visual_public_id(scene, path));
        const DvzSceneQueryTiming* t = &scene->query_executor.last_timing;
        AT(t->static_upload_count == (i == 0 ? 2u : i == 1 ? 0u : 1u));
        if (i == 2 || i == 4)
            AT(t->static_upload_bytes == 8 * DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float));
        if (i == 3 || i == 5)
            AT(t->static_upload_bytes > 8 * DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float));
    }
    AT(dvz_visual_set_visible(path, false) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &repeated, &query) == DVZ_OK);
    AT(!query.hit);

    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Resolve path queries on the finite runs around NaN and Inf rows and miss inside breaks.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_query_nonfinite_breaks(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    // Rows land at x = 8, 20, 32, 44, 56 px on the middle row.
    vec3 positions[5] = {
        {-0.75f, 0, 0}, {-0.375f, 0, 0}, {0, NAN, 0}, {0.375f, 0, 0}, {0.75f, 0, 0}};
    DvzColor colors[5] = {0};
    float widths[5] = {0};
    for (uint32_t i = 0; i < 5; i++)
    {
        colors[i] = dvz_color_rgba(255, 255, 255, 255);
        widths[i] = 8.0f;
    }
    AT(dvz_visual_set_data(path, "position", positions, 5) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 5) == DVZ_OK);
    AT(dvz_visual_set_data(path, "stroke_width_px", widths, 5) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    // Sample x, expected hit and authored edge index, join and cap. Butt caps end the runs
    // at x = 20 and x = 44; round caps reach 4 px further.
    struct
    {
        double x;
        bool hit;
        uint64_t edge;
        DvzPathJoin join;
        DvzSegmentCap cap;
    } samples[] = {
        {14, true, 0, DVZ_PATH_JOIN_MITER, DVZ_SEGMENT_CAP_BUTT},
        {50, true, 3, DVZ_PATH_JOIN_MITER, DVZ_SEGMENT_CAP_BUTT},
        {32, false, 0, DVZ_PATH_JOIN_MITER, DVZ_SEGMENT_CAP_BUTT},
        {14, true, 0, DVZ_PATH_JOIN_BEVEL, DVZ_SEGMENT_CAP_BUTT},
        {23, false, 0, DVZ_PATH_JOIN_ROUND, DVZ_SEGMENT_CAP_BUTT},
        {41, false, 0, DVZ_PATH_JOIN_ROUND, DVZ_SEGMENT_CAP_BUTT},
        {22, true, 0, DVZ_PATH_JOIN_ROUND, DVZ_SEGMENT_CAP_ROUND},
        {42, true, 3, DVZ_PATH_JOIN_ROUND, DVZ_SEGMENT_CAP_ROUND},
        {32, false, 0, DVZ_PATH_JOIN_ROUND, DVZ_SEGMENT_CAP_ROUND},
    };
    for (uint32_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++)
    {
        AT(dvz_path_set_join(path, samples[i].join, 4.0f) == DVZ_OK);
        AT(dvz_path_set_caps(path, samples[i].cap, samples[i].cap) == DVZ_OK);
        DvzQueryRequest request = {
            DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 200 + i,
            .target = DVZ_SCENE_TARGET_ITEM};
        AT(dvz_panel_query_px(panel, samples[i].x, 32, &request) == DVZ_OK);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
        DvzQueryResult query = {0};
        AT(dvz_scene_poll_query(scene, &query));
        AT(query.request_id == 200 + i);
        if (query.hit != samples[i].hit || (query.hit && query.item_id != samples[i].edge))
            log_warn(
                "nonfinite path query %u x=%g hit=%d item=%u", i, samples[i].x, query.hit,
                (uint32_t)query.item_id);
        AT(query.hit == samples[i].hit);
        if (query.hit)
            AT(query.item_id == samples[i].edge);
    }

    // An isolated finite point between invalid rows has no stroke, even with round caps.
    positions[1][0] = INFINITY;
    positions[2][1] = 0;
    positions[3][2] = NAN;
    AT(dvz_visual_set_data(path, "position", positions, 5) == DVZ_OK);
    DvzQueryRequest request = {
        DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 220,
        .target = DVZ_SCENE_TARGET_ITEM};
    AT(dvz_panel_query_px(panel, 32, 32, &request) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 220);
    AT(!query.hit);

    // Empty finite geometry must not produce an origin hit from its inert backing storage.
    for (uint32_t i = 0; i < 5; i++)
        positions[i][0] = NAN;
    AT(dvz_visual_set_data(path, "position", positions, 5) == DVZ_OK);
    request.request_id = 221;
    AT(dvz_panel_query_px(panel, 32, 32, &request) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 221);
    AT(!query.hit);

    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Thin paths answer item queries from their one-pixel line list with authored segment IDs.
 *
 * The line lies on a pixel-row boundary, so each probe checks three rows and accepts any hit
 * row; every hit must carry the expected ID, and the gap must never hit.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_thin_query_segment_ids(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    // Rows land at x = 8, 20, 32, 44, 56 px; row 2 is a gap; no line_width is needed.
    vec3 positions[5] = {
        {-0.75f, 0, 0}, {-0.375f, 0, 0}, {0, NAN, 0}, {0.375f, 0, 0}, {0.75f, 0, 0}};
    DvzColor colors[5] = {0};
    for (uint32_t i = 0; i < 5; i++)
        colors[i] = dvz_color_rgba(255, 255, 255, 255);
    AT(dvz_visual_set_data(path, "position", positions, 5) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 5) == DVZ_OK);
    AT(dvz_path_set_line_mode(path, DVZ_PATH_LINE_THIN) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    struct
    {
        double x;
        bool hit;
        uint64_t edge;
    } samples[] = {{14, true, 0}, {50, true, 3}, {32, false, 0}, {26, false, 0}};
    uint64_t request_id = 300;
    for (uint32_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++)
    {
        uint32_t hits = 0;
        for (int dy = -1; dy <= 1; dy++)
        {
            DvzQueryRequest request = {
                DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id,
                .target = DVZ_SCENE_TARGET_ITEM};
            AT(dvz_panel_query_px(panel, samples[i].x, 32 + dy, &request) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            DvzQueryResult query = {0};
            AT(dvz_scene_poll_query(scene, &query));
            AT(query.request_id == request_id);
            request_id++;
            if (!query.hit)
                continue;
            hits++;
            AT(samples[i].hit);
            AT(query.item_id == samples[i].edge);
        }
        AT(samples[i].hit ? hits >= 1 : hits == 0);
    }

    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Preserve retained rows, endpoint styles, and authored edge IDs when duplicates are lowered.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_duplicate_lowering_preserves_source(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    vec3 positions[9] = {
        {-0.5f, 0, 0}, {-0.5f, 0, 0}, {0, 0.5f, 0}, {0, 0.5f, 0},
        {0.5f, 0, 0}, {0.5f, 0, 0}, {0.75f, 0.75f, 0},
        {0.75f, 0.75f, 0}, {0.75f, 0.75f, 0},
    };
    DvzColor colors[9] = {0};
    float widths[9] = {0};
    for (uint32_t i = 0; i < 9; i++)
    {
        colors[i] = dvz_color_rgba(10 + i, 0, 0, 255);
        widths[i] = 2.0f + (float)i;
    }
    uint32_t lengths[2] = {6, 3};
    AT(dvz_visual_set_data(path, "position", positions, 9) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 9) == DVZ_OK);
    AT(dvz_visual_set_data(path, "stroke_width_px", widths, 9) == DVZ_OK);
    AT(dvz_path_set_subpaths(path, 2, lengths) == DVZ_OK);
    AT(dvz_path_set_endpoint_gaps(path, 15, 8) == DVZ_OK);
    AT(_path_stroke_cache_rebuild(path));
    const DvzPathGpuCache* cache = &_visual_family_state(path)->path.gpu;
    AT(cache->point_count == 9 && cache->segment_count == 3);
    AT(cache->vertex_count == 12 && cache->index_count == 18);
    // The first/last coincident source rows remain the open path's styles.
    AC(cache->line_width[0], widths[0], 1e-6);
    AC(cache->line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * 6 + 1], widths[5], 1e-6);
    // Each segment carries its neighbour's actual widths at their shared joint.
    AC(cache->line_width[4], widths[3], 1e-6);
    AC(cache->line_width[5], widths[5], 1e-6);
    AC(cache->line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * 4 + 2], widths[2], 1e-6);
    AC(cache->line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * 4 + 3], widths[0], 1e-6);
    AT(memcmp(&cache->color[0], &colors[0], sizeof(DvzColor)) == 0);
    AT(memcmp(&cache->color[6], &colors[5], sizeof(DvzColor)) == 0);
    AC(cache->position_next[0], positions[4][0], 1e-6);
    AC(cache->position_prev[12], positions[1][0], 1e-6);
    const DvzVisualAttr* retained = &path->attrs[_attr_index(path, "position")];
    AT(retained->item_count == 9);
    AT(memcmp(retained->data, positions, sizeof(positions)) == 0);
    DvzSceneQueryScratch scratch = {0};
    uint64_t vertex_count = 0, index_count = 0;
    AT(_path_stroke_query_geometry(path, &scratch, &vertex_count, &index_count));
    AT(vertex_count == cache->vertex_count && index_count == cache->index_count);
    AT(scratch.query_ids[0] == 2 && scratch.query_ids[4] == 4 && scratch.query_ids[8] == 6);
    AT(memcmp(
           scratch.query_line_width, cache->line_width,
           cache->vertex_count * DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float)) == 0);
    AT(memcmp(
           scratch.query_path_flags, cache->path_flags, cache->vertex_count * sizeof(uint32_t)) ==
       0);
    AT(memcmp(scratch.query_position_start, cache->position_prev, 12 * sizeof(vec3)) == 0);
    AT(memcmp(scratch.query_position_next, cache->position_next, 12 * sizeof(vec3)) == 0);

    AT(memcmp(scratch.query_path_distance, cache->path_distance,
              cache->vertex_count * DVZ_PATH_VERTEX_DATA_FLOATS * sizeof(float)) == 0);
    for (uint64_t row = 0; row < cache->vertex_count; row++)
    {
        const float* data = cache->path_distance + DVZ_PATH_VERTEX_DATA_FLOATS * row;
        uint32_t first = row < 8 ? 0 : 6;
        uint32_t last = row < 8 ? 5 : 8;
        AT(memcmp(data + 1, positions[first], sizeof(vec3)) == 0);
        AT(memcmp(data + 5, positions[last], sizeof(vec3)) == 0);
        AC(data[4], 15, 1e-6);
        AC(data[8], 8, 1e-6);
    }
    _scene_query_scratch_destroy(&scratch);

    // A repeated first/last sentinel suppresses both disks for the entire ring.
    for (uint32_t k = 0; k < 3; k++)
        positions[5][k] = positions[0][k];
    AT(dvz_visual_set_data(path, "position", positions, 9) == DVZ_OK);
    AT(_path_stroke_cache_rebuild(path));
    for (uint64_t row = 0; row < 12; row++)
    {
        AC(cache->path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * row + 4], 0, 1e-6);
        AC(cache->path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * row + 8], 0, 1e-6);
    }
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Check that render and query lowering emit the same expected finite-run edges.
 *
 * @param path path visual with retained rows
 * @param positions authored rows
 * @param rows expected start row of each emitted edge
 * @param ids expected query ID of each emitted edge (authored edge index plus one)
 * @param open expected open start and open end flags, two per emitted edge
 * @param edge_count expected emitted edge count
 * @return 0 on success
 */
static int _path_check_finite_runs(
    DvzVisual* path, vec3* positions, const uint32_t* rows, const uint32_t* ids, const bool* open,
    uint32_t edge_count)
{
    ANN(path);
    ANN(positions);
    AT(_path_stroke_cache_rebuild(path));
    const DvzPathGpuCache* cache = &_visual_family_state(path)->path.gpu;
    AT(cache->segment_count == edge_count);
    DvzSceneQueryScratch scratch = {0};
    uint64_t vertex_count = 0, index_count = 0;
    AT(_path_stroke_query_geometry(path, &scratch, &vertex_count, &index_count));
    // A path without finite edges keeps one inert placeholder: degenerate triangles, no IDs.
    const uint32_t slots = edge_count > 0 ? edge_count : 1;
    AT(vertex_count == 4u * slots && index_count == 6u * slots);
    AT(cache->vertex_count == vertex_count && cache->index_count == index_count);
    for (uint32_t k = 0; edge_count == 0 && k < 6; k++)
        AT(cache->indices[k] == 0 && scratch.query_indices[k] == 0);
    for (uint32_t k = 0; edge_count == 0 && k < 4; k++)
        AT(scratch.query_ids[k] == 0);
    for (uint32_t e = 0; e < edge_count; e++)
    {
        for (uint32_t j = 0; j < 4; j++)
        {
            const uint64_t v = 4u * e + j;
            AT(scratch.query_ids[v] == ids[e]);
            AT(memcmp(&cache->position_start[3 * v], positions[rows[e]], sizeof(vec3)) == 0);
            AT(memcmp(&cache->position_end[3 * v], positions[rows[e] + 1], sizeof(vec3)) == 0);
            // Open run ends use the authored caps instead of joining across invalid rows.
            const uint32_t flags = cache->path_flags[v];
            AT(((flags & 0x04u) == 0) == open[2 * e + 0]);
            AT(((flags & 0x08u) == 0) == open[2 * e + 1]);
            AT(scratch.query_path_flags[v] == flags);
        }
    }
    const uint64_t floats = 3u * vertex_count;
    const float* arrays[] = {cache->position_prev,         cache->position_start,
                             cache->position_end,          cache->position_next,
                             scratch.query_position_start, scratch.query_position_curr,
                             scratch.query_position_end,   scratch.query_position_next};
    for (uint32_t k = 0; k < 8; k++)
        for (uint64_t f = 0; f < floats; f++)
            AT(isfinite(arrays[k][f]));
    for (uint64_t f = 0; f < DVZ_PATH_VERTEX_DATA_FLOATS * vertex_count; f++)
    {
        AT(isfinite(cache->path_distance[f]));
        AT(cache->path_distance[f] == scratch.query_path_distance[f]);
    }
    AT(memcmp(scratch.query_position_start, cache->position_prev, floats * sizeof(float)) == 0);
    AT(memcmp(scratch.query_position_next, cache->position_next, floats * sizeof(float)) == 0);
    _scene_query_scratch_destroy(&scratch);
    return 0;
}



/**
 * Break render and query path topology at rows with a NaN or Inf coordinate.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_nonfinite_rows_break_finite_runs(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    vec3 base[11] = {0};
    vec3 pos[11] = {0};
    DvzColor colors[11] = {0};
    float widths[11] = {0};
    for (uint32_t i = 0; i < 11; i++)
    {
        base[i][0] = -0.5f + 0.1f * (float)i;
        colors[i] = dvz_color_rgba(255, 0, 0, 255);
        widths[i] = 2.0f + (float)i;
    }
    AT(dvz_visual_set_data(path, "color", colors, 11) == DVZ_OK);
    AT(dvz_visual_set_data(path, "stroke_width_px", widths, 11) == DVZ_OK);
    AT(dvz_path_set_endpoint_gaps(path, 5, 7) == DVZ_OK);
    const DvzPathGpuCache* cache = &_visual_family_state(path)->path.gpu;

    // A NaN in the middle splits the path into two capped runs with intact identity.
    memcpy(pos, base, sizeof(base));
    pos[5][1] = NAN;
    AT(dvz_visual_set_data(path, "position", pos, 11) == DVZ_OK);
    {
        const uint32_t rows[] = {0, 1, 2, 3, 6, 7, 8, 9};
        const uint32_t ids[] = {1, 2, 3, 4, 7, 8, 9, 10};
        const bool open[][2] = {{1, 0}, {0, 0}, {0, 0}, {0, 1}, {1, 0}, {0, 0}, {0, 0}, {0, 1}};
        AT(_path_check_finite_runs(path, pos, rows, ids, open[0], 8) == 0);
        // Run ends keep their own row styles, and path distance restarts after the break.
        AC(cache->line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * (4 * 3 + 2) + 1], widths[4], 1e-6);
        AC(cache->line_width[DVZ_PATH_VERTEX_WIDTH_FLOATS * (4 * 4 + 0)], widths[6], 1e-6);
        // Run ends have no neighbour across the break.
        AT((cache->path_flags[4 * 3] & DVZ_PATH_VERTEX_HAS_NEXT) == 0);
        AT((cache->path_flags[4 * 4] & DVZ_PATH_VERTEX_HAS_PREV) == 0);
        AC(cache->path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * (4 * 3 + 2)], 0.4f, 1e-5);
        AC(cache->path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * (4 * 4 + 0)], 0.0f, 1e-6);
        // Endpoint gaps stay on the authored first and last rows, not on the break.
        for (uint64_t v = 0; v < cache->vertex_count; v++)
        {
            const float* data = cache->path_distance + DVZ_PATH_VERTEX_DATA_FLOATS * v;
            AT(memcmp(data + 1, pos[0], sizeof(vec3)) == 0);
            AT(memcmp(data + 5, pos[10], sizeof(vec3)) == 0);
            AC(data[4], 5, 1e-6);
            AC(data[8], 7, 1e-6);
        }
    }

    // Non-finite first and last rows remove both authored endpoints and their gap disks.
    memcpy(pos, base, sizeof(base));
    pos[0][0] = INFINITY;
    pos[10][2] = NAN;
    AT(dvz_visual_set_data(path, "position", pos, 11) == DVZ_OK);
    {
        const uint32_t rows[] = {1, 2, 3, 4, 5, 6, 7, 8};
        const uint32_t ids[] = {2, 3, 4, 5, 6, 7, 8, 9};
        const bool open[][2] = {{1, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 1}};
        AT(_path_check_finite_runs(path, pos, rows, ids, open[0], 8) == 0);
        AC(cache->line_width[0], widths[1], 1e-6);
        for (uint64_t v = 0; v < cache->vertex_count; v++)
        {
            const float* data = cache->path_distance + DVZ_PATH_VERTEX_DATA_FLOATS * v;
            for (uint32_t f = 1; f < DVZ_PATH_VERTEX_DATA_FLOATS; f++)
                AC(data[f], 0, 1e-6);
        }
    }

    // Consecutive invalid rows form one break.
    memcpy(pos, base, sizeof(base));
    pos[5][1] = -INFINITY;
    pos[6][0] = NAN;
    AT(dvz_visual_set_data(path, "position", pos, 11) == DVZ_OK);
    {
        const uint32_t rows[] = {0, 1, 2, 3, 7, 8, 9};
        const uint32_t ids[] = {1, 2, 3, 4, 8, 9, 10};
        const bool open[][2] = {{1, 0}, {0, 0}, {0, 0}, {0, 1}, {1, 0}, {0, 0}, {0, 1}};
        AT(_path_check_finite_runs(path, pos, rows, ids, open[0], 7) == 0);
    }

    // An isolated finite point draws nothing, even when its row is duplicated.
    memcpy(pos, base, sizeof(base));
    pos[4][0] = pos[4][1] = pos[4][2] = NAN;
    pos[7][1] = NAN;
    memcpy(pos[6], pos[5], sizeof(vec3));
    AT(dvz_visual_set_data(path, "position", pos, 11) == DVZ_OK);
    {
        const uint32_t rows[] = {0, 1, 2, 8, 9};
        const uint32_t ids[] = {1, 2, 3, 9, 10};
        const bool open[][2] = {{1, 0}, {0, 0}, {0, 1}, {1, 0}, {0, 1}};
        AT(_path_check_finite_runs(path, pos, rows, ids, open[0], 5) == 0);
    }

    // A path without finite rows emits no geometry.
    for (uint32_t i = 0; i < 11; i++)
        pos[i][0] = pos[i][1] = pos[i][2] = NAN;
    AT(dvz_visual_set_data(path, "position", pos, 11) == DVZ_OK);
    AT(_path_check_finite_runs(path, pos, NULL, NULL, NULL, 0) == 0);

    // A NaN inside a closed ring opens it there; the runs still join through the sentinel.
    // The explicit point-only subpath keeps its single degenerate stroke.
    vec3 ring[9] = {
        {-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {0.5f, 0.5f, 0}, {0, NAN, 0},     {-0.5f, 0.5f, 0},
        {-0.5f, -0.5f, 0}, {0.2f, 0.2f, 0},  {0.2f, 0.2f, 0}, {0.2f, 0.2f, 0},
    };
    uint32_t lengths[2] = {6, 3};
    DvzVisual* rings = dvz_path(scene, 0);
    ANN(rings);
    AT(dvz_visual_set_data(rings, "position", ring, 9) == DVZ_OK);
    AT(dvz_visual_set_data(rings, "color", colors, 9) == DVZ_OK);
    AT(dvz_visual_set_data(rings, "stroke_width_px", widths, 9) == DVZ_OK);
    AT(dvz_path_set_subpaths(rings, 2, lengths) == DVZ_OK);
    AT(dvz_path_set_endpoint_gaps(rings, 5, 7) == DVZ_OK);
    cache = &_visual_family_state(rings)->path.gpu;
    {
        const uint32_t rows[] = {0, 1, 4, 6};
        const uint32_t ids[] = {1, 2, 5, 6};
        const bool open[][2] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
        AT(_path_check_finite_runs(rings, ring, rows, ids, open[0], 4) == 0);
        AT(memcmp(&cache->position_prev[0], ring[4], sizeof(vec3)) == 0);
        AT(memcmp(&cache->position_next[3 * (4 * 2 + 2)], ring[1], sizeof(vec3)) == 0);
        // Closed rings ignore gaps; the open point-only subpath keeps them.
        AC(cache->path_distance[4], 0, 1e-6);
        AC(cache->path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * 12 + 4], 5, 1e-6);
        AC(cache->path_distance[DVZ_PATH_VERTEX_DATA_FLOATS * 12 + 8], 7, 1e-6);
    }

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Require round path queries to cover the same bounded capsules as rendered strokes.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_query_round_degenerate_coverage(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    vec3 positions[6] = {
        {-0.6f, -0.3f, 0}, {-0.6f, -0.3f, 0}, {0, 0, 0},
        {-0.6f, -0.29f, 0}, {-0.6f, -0.29f, 0}, {-0.60001f, -0.29001f, 0},
    };
    DvzColor colors[6] = {0};
    float widths[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
    {
        colors[i] = dvz_color_rgba(255, 0, 0, 255);
        widths[i] = 12.0f;
    }
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_visual_set_data(path, "position", positions, 6) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 6) == DVZ_OK);
    AT(dvz_visual_set_data(path, "stroke_width_px", widths, 6) == DVZ_OK);
    AT(dvz_path_set_join(path, DVZ_PATH_JOIN_ROUND, 4.0f) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    // The reversal at (32,32) must include its outer round disk. Samples more
    // than the stroke radius plus AA away from every edge must still miss.
    const double points[][2] = {
        {32, 32}, {35, 32}, {32, 28}, {33, 35}, {35, 34},
        {40, 32}, {32, 22}, {43, 42}, {10, 20}, {50, 50},
    };
    for (uint32_t i = 0; i < 10; i++)
    {
        DvzQueryRequest request = {
            DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 100 + i,
            .target = DVZ_SCENE_TARGET_ITEM};
        AT(dvz_panel_query_px(panel, points[i][0], points[i][1], &request) == DVZ_OK);
    }
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 10);
    for (uint32_t i = 0; i < 10; i++)
    {
        DvzQueryResult result = {0};
        AT(dvz_scene_poll_query(scene, &result));
        AT(result.request_id == 100 + i);
        if (result.hit != (i < 5))
            log_warn("round path query sample %u (%g,%g) hit %d status %d",
                     i, points[i][0], points[i][1], result.hit, result.status);
        AT(result.hit == (i < 5));
        if (result.hit)
        {
            AT(result.visual_family == DVZ_SCENE_VISUAL_FAMILY_PATH);
            AT(result.item_id < 5);
        }
        else
            AT(result.status == DVZ_QUERY_STATUS_MISS);
    }
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Link every path segment to its neighbours' widths and flag the closing joint of a ring.
 *
 * Open runs link adjacent segments, non-finite rows break the link, and the first and last
 * segments of a ring link across its closing joint, flagged on both sides. The query request
 * carries the same widths and flags as the render cache.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_neighbour_widths_link_joints(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    const uint32_t stride = 4 * DVZ_PATH_VERTEX_WIDTH_FLOATS;
    const uint32_t wrap = DVZ_PATH_VERTEX_WRAP_START | DVZ_PATH_VERTEX_WRAP_END;

    // Open subpath of four points, then a closed square ring of five rows.
    vec3 positions[9] = {
        {-0.9f, 0, 0}, {-0.6f, 0, 0},   {-0.6f, 0.3f, 0}, {-0.3f, 0.3f, 0}, {0, 0, 0},
        {0.4f, 0, 0},  {0.4f, 0.4f, 0}, {0, 0.4f, 0},     {0, 0, 0},
    };
    DvzColor colors[9] = {0};
    float widths[9] = {0};
    for (uint32_t i = 0; i < 9; i++)
    {
        colors[i] = dvz_color_rgba(255, 0, 0, 255);
        widths[i] = 2.0f + 2.0f * (float)i;
    }
    uint32_t lengths[2] = {4, 5};
    AT(dvz_visual_set_data(path, "position", positions, 9) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, 9) == DVZ_OK);
    AT(dvz_visual_set_data(path, "stroke_width_px", widths, 9) == DVZ_OK);
    AT(dvz_path_set_subpaths(path, 2, lengths) == DVZ_OK);
    AT(_path_stroke_cache_rebuild(path));
    const DvzPathGpuCache* cache = &_visual_family_state(path)->path.gpu;
    AT(cache->segment_count == 7);
    // Expected (start, end, previous joint, previous far, next joint, next far) per segment;
    // slots without a neighbour repeat the segment's own width at that end.
    const float expected[7][6] = {
        {widths[0], widths[1], widths[0], widths[0], widths[1], widths[2]},
        {widths[1], widths[2], widths[1], widths[0], widths[2], widths[3]},
        {widths[2], widths[3], widths[2], widths[1], widths[3], widths[3]},
        {widths[4], widths[5], widths[8], widths[7], widths[5], widths[6]},
        {widths[5], widths[6], widths[5], widths[4], widths[6], widths[7]},
        {widths[6], widths[7], widths[6], widths[5], widths[7], widths[8]},
        {widths[7], widths[8], widths[7], widths[6], widths[4], widths[5]},
    };
    const uint32_t expected_wrap[7] = {
        0, 0, 0, DVZ_PATH_VERTEX_WRAP_START, 0, 0, DVZ_PATH_VERTEX_WRAP_END};
    for (uint32_t s = 0; s < 7; s++)
    {
        for (uint32_t j = 0; j < 4; j++)
        {
            const float* w = &cache->line_width[stride * s + DVZ_PATH_VERTEX_WIDTH_FLOATS * j];
            for (uint32_t k = 0; k < DVZ_PATH_VERTEX_WIDTH_FLOATS; k++)
                AC(w[k], expected[s][k], 1e-6);
            AT((cache->path_flags[4 * s + j] & wrap) == expected_wrap[s]);
        }
    }
    DvzSceneQueryScratch scratch = {0};
    uint64_t vertex_count = 0, index_count = 0;
    AT(_path_stroke_query_geometry(path, &scratch, &vertex_count, &index_count));
    AT(vertex_count == cache->vertex_count);
    AT(memcmp(
           scratch.query_line_width, cache->line_width,
           vertex_count * DVZ_PATH_VERTEX_WIDTH_FLOATS * sizeof(float)) == 0);
    AT(memcmp(scratch.query_path_flags, cache->path_flags, vertex_count * sizeof(uint32_t)) == 0);
    _scene_query_scratch_destroy(&scratch);

    // A non-finite row breaks the open subpath: the remaining edge (2, 3) links to nothing.
    positions[1][1] = NAN;
    AT(dvz_visual_set_data(path, "position", positions, 9) == DVZ_OK);
    AT(_path_stroke_cache_rebuild(path));
    AT(cache->segment_count == 5);
    const float* lone = &cache->line_width[0];
    AC(lone[0], widths[2], 1e-6);
    AC(lone[1], widths[3], 1e-6);
    AC(lone[2], widths[2], 1e-6);
    AC(lone[3], widths[2], 1e-6);
    AC(lone[4], widths[3], 1e-6);
    AC(lone[5], widths[3], 1e-6);
    const uint32_t links = DVZ_PATH_VERTEX_HAS_PREV | DVZ_PATH_VERTEX_HAS_NEXT | wrap;
    AT((cache->path_flags[0] & links) == 0);
    AT((cache->path_flags[4 * 1] & wrap) == DVZ_PATH_VERTEX_WRAP_START);

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Query a path item where a tapered neighbour does not cover the incoming stroke.
 *
 * The audit counterexample of test_app_offscreen_path_tapered_join_keeps_coverage: at pixel
 * center (123.5, 133.5) only the incoming segment covers, so the query must hit item 0; a pixel
 * covered only by the tapered outgoing segment hits item 1. A second fixture joins a segment to
 * a neighbour crossing the near plane: queries on the visible centerlines hit their segments,
 * and a point beside the visible neighbour misses. A third fixture puts the joint 9000 px
 * outside the panel: its long miter tip still crosses the panel and must resolve its halves.
 * Its duplicate-row variant joins the wide incoming segment to a narrow one through a repeated
 * joint row; the wide incoming half must still resolve. Long linked bodies whose joint lies far
 * outside the panel resolve their overlap by ownership whether one or both frames cut the joint.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_query_join_ownership(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    uint64_t request_id = 400;

    // Audit counterexample in a 160x160 panel: x = 80 (1 + x_ndc), y = 80 (1 - y_ndc).
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, 160, 160, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        DvzVisual* path = dvz_path(scene, 0);
        ANN(path);
        dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
        const float px[3][2] = {{28, 128}, {128, 128}, {128, 140}};
        vec3 positions[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
        {
            positions[i][0] = px[i][0] / 80.0f - 1.0f;
            positions[i][1] = 1.0f - px[i][1] / 80.0f;
        }
        DvzColor colors[3] = {
            dvz_color_rgba(255, 0, 0, 255), dvz_color_rgba(255, 0, 0, 255),
            dvz_color_rgba(255, 0, 0, 255)};
        float widths[3] = {14.0f, 14.0f, 1.0f};
        AT(dvz_visual_set_data(path, "position", positions, 3) == DVZ_OK);
        AT(dvz_visual_set_data(path, "color", colors, 3) == DVZ_OK);
        AT(dvz_visual_set_data(path, "stroke_width_px", widths, 3) == DVZ_OK);
        AT(dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

        // (x, y, expected item + 1, or 0 for a miss)
        const double samples[][3] = {{123.5, 133.5, 1}, {128.5, 137.5, 2}, {60.5, 150.5, 0}};
        const DvzPathJoin joins[] = {
            DVZ_PATH_JOIN_ROUND, DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_BEVEL};
        for (uint32_t j = 0; j < 3; j++)
        {
            AT(dvz_path_set_join(path, joins[j], 4.0f) == DVZ_OK);
            for (uint32_t i = 0; i < 3; i++)
            {
                DvzQueryRequest request = {
                    DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = ++request_id,
                    .target = DVZ_SCENE_TARGET_ITEM};
                AT(dvz_panel_query_px(panel, samples[i][0], samples[i][1], &request) == DVZ_OK);
                AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
                DvzQueryResult query = {0};
                AT(dvz_scene_poll_query(scene, &query));
                AT(query.request_id == request_id);
                const bool expect = samples[i][2] > 0.5;
                const uint64_t expected_item = expect ? (uint64_t)samples[i][2] - 1 : 0;
                if (query.hit != expect || (expect && query.item_id != expected_item))
                    log_warn(
                        "tapered join query join %d (%g,%g) hit=%d item=%u", joins[j],
                        samples[i][0], samples[i][1], query.hit, (uint32_t)query.item_id);
                AT(query.hit == expect);
                if (expect)
                    AT(query.item_id == expected_item);
            }
        }
        dvz_scene_destroy(scene);
    }

    // Far joint whose miter tip crosses a 256x256 panel: x = 128 (1 + x_ndc), y = 128 (1 - y_ndc).
    // At x = 128.5 the incoming half covers y in [122.2, 128.5) and the outgoing half
    // [128.5, 134.8]; see test_app_offscreen_path_far_joint_miter_reaches_view. The second
    // variant repeats the joint row with a narrow style (A, J, J, B, widths 40, 40, 1, 1): the
    // wide incoming half (item 0) must still answer, and the narrow outgoing half ends about
    // 333 px past the joint, so its side of the bisector misses.
    for (uint32_t variant = 0; variant < 2; variant++)
    {
        const bool duplicate = variant == 1;
        const uint32_t count = duplicate ? 4 : 3;
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, 256, 256, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        DvzVisual* path = dvz_path(scene, 0);
        ANN(path);
        dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
        const float px[2][4][2] = {
            {{-10000, 127}, {-9000, 128.5f}, {-10000, 130}, {0, 0}},
            {{-10000, 127}, {-9000, 128.5f}, {-9000, 128.5f}, {-10000, 130}}};
        vec3 positions[4] = {0};
        for (uint32_t i = 0; i < count; i++)
        {
            positions[i][0] = px[variant][i][0] / 128.0f - 1.0f;
            positions[i][1] = 1.0f - px[variant][i][1] / 128.0f;
        }
        DvzColor colors[4] = {
            dvz_color_rgba(255, 0, 0, 255), dvz_color_rgba(255, 0, 0, 255),
            dvz_color_rgba(255, 0, 0, 255), dvz_color_rgba(255, 0, 0, 255)};
        float widths[2][4] = {{40.0f, 40.0f, 40.0f, 0.0f}, {40.0f, 40.0f, 1.0f, 1.0f}};
        AT(dvz_visual_set_data(path, "position", positions, count) == DVZ_OK);
        AT(dvz_visual_set_data(path, "color", colors, count) == DVZ_OK);
        AT(dvz_visual_set_data(path, "stroke_width_px", widths[variant], count) == DVZ_OK);
        AT(dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
        AT(dvz_path_set_join(path, DVZ_PATH_JOIN_MITER, 2000.0f) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
        // (x, y, expected item + 1, or 0 for a miss)
        const double samples[2][7][3] = {
            {{128.5, 125.5, 1},
             {128.5, 131.5, 2},
             {8.5, 125.5, 1},
             {248.5, 131.5, 2},
             {128.5, 110.5, 0},
             {128.5, 146.5, 0},
             {248.5, 125.5, 1}},
            {{128.5, 125.5, 1},
             {128.5, 131.5, 0},
             {8.5, 125.5, 1},
             {248.5, 131.5, 0},
             {128.5, 110.5, 0},
             {128.5, 146.5, 0},
             {248.5, 125.5, 1}}};
        for (uint32_t i = 0; i < 7; i++)
        {
            const double* sample = samples[variant][i];
            DvzQueryRequest request = {
                DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = ++request_id,
                .target = DVZ_SCENE_TARGET_ITEM};
            AT(dvz_panel_query_px(panel, sample[0], sample[1], &request) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            DvzQueryResult query = {0};
            AT(dvz_scene_poll_query(scene, &query));
            AT(query.request_id == request_id);
            const bool expect = sample[2] > 0.5;
            const uint64_t expected_item = expect ? (uint64_t)sample[2] - 1 : 0;
            if (query.hit != expect || (expect && query.item_id != expected_item))
                log_warn(
                    "far miter query %u (%g,%g) hit=%d item=%u", variant, sample[0], sample[1],
                    query.hit, (uint32_t)query.item_id);
            AT(query.hit == expect);
            if (expect)
                AT(query.item_id == expected_item);
        }
        // Endpoint disks remain active on a giant offscreen proxy. The disk centered at
        // x=-10000 with radius10128 excludes x126.5 and preserves x131.5 at y125.5.
        const float gap_radii[3][2] = {{10128, 0}, {0, 10128}, {10128, 10128}};
        for (uint32_t gap = 0; gap < 3; gap++)
        {
            AT(dvz_path_set_endpoint_gaps(path, gap_radii[gap][0], gap_radii[gap][1]) == DVZ_OK);
            for (uint32_t side = 0; side < 2; side++)
            {
                DvzQueryRequest request = {
                    DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = ++request_id,
                    .target = DVZ_SCENE_TARGET_ITEM};
                AT(dvz_panel_query_px(panel, side ? 131.5 : 126.5, 125.5, &request) == DVZ_OK);
                AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
                DvzQueryResult query = {0};
                AT(dvz_scene_poll_query(scene, &query));
                AT(query.request_id == request_id);
                AT(query.hit == (side != 0));
                if (side)
                    AT(query.item_id == 0);
            }
        }
        dvz_scene_destroy(scene);
    }

    // Long linked bodies whose joint lies at x = -9000, far outside a 256x256 panel; see
    // test_app_offscreen_path_far_joint_bodies_share_ownership. Where both bodies cover, the
    // segment with the smaller edge distance answers even though one or both frames cut the
    // joint. Duplicate rows: item 0 is the wide segment, item 2 the narrow one (authored rows
    // 2 to 3). Three rows: items 0 and 1.
    for (uint32_t c = 0; c < 3; c++)
    {
        const uint32_t count = c < 2 ? 4 : 3;
        const float y_joint = c == 1 ? 129.0f : 128.5f;
        const float y_far = c == 1 ? 151.5f : 143.5f;
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, 256, 256, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        DvzVisual* path = dvz_path(scene, 0);
        ANN(path);
        dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
        const float px[4][2] = {
            {1000, y_joint},
            {-9000, y_joint},
            {count == 4 ? -9000 : 1000, count == 4 ? y_joint : y_far},
            {1000, y_far}};
        vec3 positions[4] = {0};
        for (uint32_t i = 0; i < count; i++)
        {
            positions[i][0] = px[i][0] / 128.0f - 1.0f;
            positions[i][1] = 1.0f - px[i][1] / 128.0f;
        }
        DvzColor colors[4] = {
            dvz_color_rgba(255, 0, 0, 255), dvz_color_rgba(255, 0, 0, 255),
            dvz_color_rgba(255, 0, 0, 255), dvz_color_rgba(255, 0, 0, 255)};
        float widths[3][4] = {
            {40.0f, 40.0f, 4.0f, 4.0f}, {40.0f, 40.0f, 4.0f, 4.0f}, {30.0f, 30.0f, 30.0f, 0.0f}};
        AT(dvz_visual_set_data(path, "position", positions, count) == DVZ_OK);
        AT(dvz_visual_set_data(path, "color", colors, count) == DVZ_OK);
        AT(dvz_visual_set_data(path, "stroke_width_px", widths[c], count) == DVZ_OK);
        AT(dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
        AT(dvz_path_set_join(path, DVZ_PATH_JOIN_MITER, c < 2 ? 2000.0f : 4.0f) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
        // (x, y, expected item + 1, or 0 for a miss). Edge distances (wide/incoming, other):
        // case 0 (128.5, 142.5): -6 and -1.69; case 1 (128.5, 147.5): -1.5 and 0.04,
        // (128.5, 150.5): 1.5 and -1.04; case 2 (128.5, 131.5): -12 and -4.31,
        // (128.5, 150.5): 7 and -6.69.
        const double samples[3][3][3] = {
            {{128.5, 142.5, 1}, {128.5, 120.5, 1}, {128.5, 170.5, 0}},
            {{128.5, 147.5, 1}, {128.5, 150.5, 3}, {128.5, 170.5, 0}},
            {{128.5, 131.5, 1}, {128.5, 150.5, 2}, {128.5, 170.5, 0}}};
        for (uint32_t i = 0; i < 3; i++)
        {
            const double* sample = samples[c][i];
            DvzQueryRequest request = {
                DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = ++request_id,
                .target = DVZ_SCENE_TARGET_ITEM};
            AT(dvz_panel_query_px(panel, sample[0], sample[1], &request) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            DvzQueryResult query = {0};
            AT(dvz_scene_poll_query(scene, &query));
            AT(query.request_id == request_id);
            const bool expect = sample[2] > 0.5;
            const uint64_t expected_item = expect ? (uint64_t)sample[2] - 1 : 0;
            if (query.hit != expect || (expect && query.item_id != expected_item))
                log_warn(
                    "far bodies query %u (%g,%g) hit=%d item=%u", c, sample[0], sample[1],
                    query.hit, (uint32_t)query.item_id);
            AT(query.hit == expect);
            if (expect)
                AT(query.item_id == expected_item);
        }
        dvz_scene_destroy(scene);
    }

    // Neighbour crossing the near plane in a 96x96 perspective panel.
    {
        DvzScene* scene = dvz_scene();
        ANN(scene);
        DvzFigure* figure = dvz_figure(scene, 96, 96, 0);
        ANN(figure);
        DvzPanel* panel = dvz_panel_full(figure);
        ANN(panel);
        DvzCameraDesc camera = dvz_camera_desc();
        camera.projection.fov_y = GLM_PI_4f;
        camera.projection.near_clip = 0.1f;
        camera.projection.far_clip = 100.0f;
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        DvzVisual* path = dvz_path(scene, 0);
        ANN(path);
        dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
        vec3 positions[3] = {{-0.6f, -0.1f, 0.0f}, {0.1f, -0.1f, 0.0f}, {0.3f, 0.2f, 3.5f}};
        DvzColor colors[3] = {
            dvz_color_rgba(255, 0, 0, 255), dvz_color_rgba(255, 0, 0, 255),
            dvz_color_rgba(255, 0, 0, 255)};
        float widths[3] = {12.0f, 6.0f, 6.0f};
        AT(dvz_visual_set_data(path, "position", positions, 3) == DVZ_OK);
        AT(dvz_visual_set_data(path, "color", colors, 3) == DVZ_OK);
        AT(dvz_visual_set_data(path, "stroke_width_px", widths, 3) == DVZ_OK);
        AT(dvz_path_set_caps(path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) == DVZ_OK);
        AT(dvz_path_set_join(path, DVZ_PATH_JOIN_ROUND, 4.0f) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);

        // Independent oracle: clip each segment at the near plane, then project.
        DvzMVP mvp = {0};
        _scene_panel_apply_mvp(panel, &mvp);
        vec4 clip[3] = {0};
        for (uint32_t i = 0; i < 3; i++)
        {
            vec4 world = {positions[i][0], positions[i][1], positions[i][2], 1.0f};
            vec4 model = {0}, view = {0};
            glm_mat4_mulv(mvp.model, world, model);
            glm_mat4_mulv(mvp.view, model, view);
            glm_mat4_mulv(mvp.proj, view, clip[i]);
        }
        AT(clip[1][2] + clip[1][3] > 0.0f && clip[2][2] + clip[2][3] < 0.0f);
        const float d1 = clip[1][2] + clip[1][3], d2 = clip[2][2] + clip[2][3];
        vec4 cut = {0};
        glm_vec4_lerp(clip[1], clip[2], d1 / (d1 - d2), cut);
        AT(cut[3] > 0.0f);
        vec2 q[3] = {0};
        const float* points[3] = {clip[0], clip[1], cut};
        for (uint32_t i = 0; i < 3; i++)
        {
            q[i][0] = 48.0f * (1.0f + points[i][0] / points[i][3]);
            q[i][1] = 48.0f * (1.0f - points[i][1] / points[i][3]);
        }
        // Middle of the first segment, and 8 px along the visible neighbour.
        const float out_l = hypotf(q[2][0] - q[1][0], q[2][1] - q[1][1]);
        AT(out_l > 10.0f);
        const vec2 on_first = {0.5f * (q[0][0] + q[1][0]), 0.5f * (q[0][1] + q[1][1])};
        const vec2 on_next = {
            q[1][0] + 8.0f * (q[2][0] - q[1][0]) / out_l,
            q[1][1] + 8.0f * (q[2][1] - q[1][1]) / out_l};
        // 10 px beside the visible neighbour, on the side away from the first segment.
        vec2 beside = {
            on_next[0] - 10.0f * (q[2][1] - q[1][1]) / out_l,
            on_next[1] + 10.0f * (q[2][0] - q[1][0]) / out_l};
        if (hypotf(beside[0] - on_first[0], beside[1] - on_first[1]) <
            hypotf(on_next[0] - on_first[0], on_next[1] - on_first[1]))
        {
            beside[0] = 2.0f * on_next[0] - beside[0];
            beside[1] = 2.0f * on_next[1] - beside[1];
        }
        AT(on_first[0] > 0 && on_first[0] < 96 && on_first[1] > 0 && on_first[1] < 96);
        AT(on_next[0] > 0 && on_next[0] < 96 && on_next[1] > 0 && on_next[1] < 96);
        // That point is outside both visible strokes and their joins.
        AT(beside[0] > 0 && beside[0] < 96 && beside[1] > 0 && beside[1] < 96);
        for (uint32_t s = 0; s < 2; s++)
        {
            const float ex = q[s + 1][0] - q[s][0], ey = q[s + 1][1] - q[s][1];
            const float l2 = ex * ex + ey * ey;
            float t = ((beside[0] - q[s][0]) * ex + (beside[1] - q[s][1]) * ey) / l2;
            t = fminf(fmaxf(t, 0.0f), 1.0f);
            AT(hypotf(beside[0] - q[s][0] - t * ex, beside[1] - q[s][1] - t * ey) > 8.0f);
        }
        const float* targets[3] = {on_first, on_next, beside};
        const int expected[3] = {0, 1, -1};
        for (uint32_t i = 0; i < 3; i++)
        {
            const double x = floor(targets[i][0]) + 0.5, y = floor(targets[i][1]) + 0.5;
            DvzQueryRequest request = {
                DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = ++request_id,
                .target = DVZ_SCENE_TARGET_ITEM};
            AT(dvz_panel_query_px(panel, x, y, &request) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            DvzQueryResult query = {0};
            AT(dvz_scene_poll_query(scene, &query));
            AT(query.request_id == request_id);
            if (query.hit != (expected[i] >= 0) ||
                (query.hit && query.item_id != (uint64_t)expected[i]))
                log_warn(
                    "near-plane join query (%g,%g) hit=%d item=%u", x, y, query.hit,
                    (uint32_t)query.item_id);
            AT(query.hit == (expected[i] >= 0));
            if (expected[i] >= 0)
                AT(query.item_id == (uint64_t)expected[i]);
        }
        dvz_scene_destroy(scene);
    }

    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Resolve the authored spike edges at the tip of a dense one-sample spike for every join.
 *
 * About ten samples per pixel follow a +-2 px baseline; one sample reaches 25 px below it.
 * Queries inside the spike stroke near its tip and at mid-depth must hit one of the two spike
 * edges, and a query past the stroke envelope beyond the tip must miss.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_path_query_dense_spike_tip(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    // 128x64 px: x = 64 (1 + x_ndc), y = 32 (1 - y_ndc). The tip row k lands at (64, 57.6).
    const uint32_t n = 1201, k = n / 2;
    vec3* positions = (vec3*)dvz_calloc(n, sizeof(vec3));
    DvzColor* colors = (DvzColor*)dvz_calloc(n, sizeof(DvzColor));
    float* widths = (float*)dvz_calloc(n, sizeof(float));
    ANN(positions);
    ANN(colors);
    ANN(widths);
    uint32_t state = 1234u;
    for (uint32_t i = 0; i < n; i++)
    {
        state = state * 1664525u + 1013904223u;
        const float noise = (float)(state >> 8) / 16777216.0f * 2.0f - 1.0f;
        positions[i][0] = -0.9f + 1.8f * (float)i / (float)(n - 1);
        positions[i][1] = 0.0625f * noise;
        colors[i] = dvz_color_rgba(255, 255, 255, 255);
        widths[i] = 3.0f;
    }
    positions[k][1] = -0.8f;

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 128, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel_full(figure);
    ANN(panel);
    DvzVisual* path = dvz_path(scene, 0);
    ANN(path);
    dvz_visual_set_query_capabilities(path, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_visual_set_data(path, "position", positions, n) == DVZ_OK);
    AT(dvz_visual_set_data(path, "color", colors, n) == DVZ_OK);
    AT(dvz_visual_set_data(path, "stroke_width_px", widths, n) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, path, NULL) == DVZ_OK);
    dvz_free(positions);
    dvz_free(colors);
    dvz_free(widths);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    // Near the tip, at mid-depth, and 5 px past the tip (beyond the 2.5 px round envelope).
    const double samples[][3] = {{64.0, 56.0, 1}, {64.0, 45.0, 1}, {64.0, 62.6, 0}};
    const DvzPathJoin joins[] = {DVZ_PATH_JOIN_MITER, DVZ_PATH_JOIN_ROUND, DVZ_PATH_JOIN_BEVEL};
    for (uint32_t j = 0; j < 3; j++)
    {
        AT(dvz_path_set_join(path, joins[j], 4.0f) == DVZ_OK);
        for (uint32_t i = 0; i < 3; i++)
        {
            DvzQueryRequest request = {
                DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 300 + 3 * j + i,
                .target = DVZ_SCENE_TARGET_ITEM};
            AT(dvz_panel_query_px(panel, samples[i][0], samples[i][1], &request) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            DvzQueryResult query = {0};
            AT(dvz_scene_poll_query(scene, &query));
            AT(query.request_id == 300 + 3 * j + i);
            const bool expect = samples[i][2] > 0.5;
            if (query.hit != expect || (query.hit && query.item_id != k - 1 && query.item_id != k))
                log_warn(
                    "dense spike query join %d (%g,%g) hit=%d item=%u", joins[j], samples[i][0],
                    samples[i][1], query.hit, (uint32_t)query.item_id);
            AT(query.hit == expect);
            if (query.hit)
                AT(query.item_id == k - 1 || query.item_id == k);
        }
    }

    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native straight-vector queries resolve vector identity.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_vector_query_resolves_straight_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* vector = dvz_vector(scene, 0);
    ANN(vector);
    dvz_visual_set_query_capabilities(vector, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 position[2] = {
        {-0.75f, -0.5f, 0.0f},
        {-0.75f, 0.0f, 0.0f},
    };
    vec3 displacement[2] = {
        {1.5f, 0.0f, 0.0f},
        {1.5f, 0.0f, 0.0f},
    };
    DvzColor color[2] = {
        {255, 255, 255, 255},
        {255, 255, 255, 255},
    };
    float width[2] = {12.0f, 12.0f};
    AT(dvz_visual_set_data(vector, "position", position, 2) == 0);
    AT(dvz_visual_set_data(vector, "vector", displacement, 2) == 0);
    AT(dvz_visual_set_data(vector, "color", color, 2) == 0);
    AT(dvz_visual_set_data(vector, "stroke_width_px", width, 2) == 0);
    DvzVectorStyle style = dvz_vector_style();
    style.start_cap = DVZ_SEGMENT_CAP_BUTT;
    style.end_cap = DVZ_SEGMENT_CAP_BUTT;
    AT(dvz_vector_set_style(vector, &style) == 0);
    AT(dvz_panel_add_visual(panel, vector, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 75, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 75);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_VECTOR);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 1);
    AT(query.item_id == 1);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native curved-vector queries resolve vector identity.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_vector_query_resolves_curved_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* vector = dvz_vector(scene, 0);
    ANN(vector);
    dvz_visual_set_query_capabilities(vector, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 position[3] = {
        {-0.75f, 0.0f, 0.0f},
        {0.0f, 0.0f, 0.0f},
        {0.75f, 0.0f, 0.0f},
    };
    DvzColor color[3] = {
        {255, 255, 255, 255},
        {255, 255, 255, 255},
        {255, 255, 255, 255},
    };
    float width[3] = {12.0f, 12.0f, 12.0f};
    uint32_t subpaths[1] = {3};
    AT(dvz_visual_set_data(vector, "position", position, 3) == 0);
    AT(dvz_visual_set_data(vector, "color", color, 3) == 0);
    AT(dvz_visual_set_data(vector, "stroke_width_px", width, 3) == 0);
    AT(dvz_vector_set_subpaths(vector, 1, subpaths) == 0);
    DvzVectorStyle style = dvz_vector_style();
    style.start_cap = DVZ_SEGMENT_CAP_BUTT;
    style.end_cap = DVZ_SEGMENT_CAP_BUTT;
    AT(dvz_vector_set_style(vector, &style) == 0);
    AT(dvz_panel_add_visual(panel, vector, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 77, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 77);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_VECTOR);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 1);
    AT(query.item_id == 1);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native primitive queries resolve primitive identity.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_primitive_query_resolves_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* primitive = dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
    ANN(primitive);
    dvz_visual_set_query_capabilities(primitive, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 primitive_pos[6] = {
        {-0.9f, -0.7f, 0.0f},
        {-0.9f, 0.7f, 0.0f},
        {-0.1f, 0.0f, 0.0f},
        {0.1f, -0.7f, 0.0f},
        {0.1f, 0.7f, 0.0f},
        {0.9f, 0.0f, 0.0f},
    };
    DvzColor primitive_color[6] = {
        {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255},
        {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255},
    };
    DvzVisualDataUpdate primitive_updates[] = {
        {.attr_name = "position", .data = primitive_pos, .item_count = 6},
        {.attr_name = "color", .data = primitive_color, .item_count = 6},
    };
    AT(dvz_visual_set_data_many(primitive, primitive_updates, 2) == 0);
    AT(dvz_panel_add_visual(panel, primitive, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 81, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 81);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_PRIMITIVE);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 1);
    AT(query.item_id == 1);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native mesh queries resolve non-indexed triangle identity.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_mesh_query_resolves_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* mesh = dvz_mesh(scene, 0);
    ANN(mesh);
    dvz_visual_set_query_capabilities(
        mesh, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE);
    vec3 mesh_pos[6] = {
        {-0.8f, -0.8f, 0.0f},
        {-0.8f, 0.8f, 0.0f},
        {0.8f, -0.8f, 0.0f},
        {0.8f, -0.8f, 0.0f},
        {-0.8f, 0.8f, 0.0f},
        {0.8f, 0.8f, 0.0f},
    };
    vec3 mesh_normals[6] = {
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, 1.0f},
    };
    DvzVisualDataUpdate mesh_updates[] = {
        {.attr_name = "position", .data = mesh_pos, .item_count = 6},
        {.attr_name = "normal", .data = mesh_normals, .item_count = 6},
    };
    AT(dvz_visual_set_data_many(mesh, mesh_updates, 2) == 0);
    DvzLinkChannel* channel = dvz_link_channel(scene, "mesh-items-and-faces");
    ANN(channel);
    uint64_t item_keys[1] = {0};
    uint64_t face_keys[2] = {314, UINT64_C(0xFFFFFFFFFFFFFEC5)};
    AT(dvz_visual_set_link_keys(mesh, channel, item_keys, 1) == DVZ_OK);
    AT_EXPECTED_ERROR_STRICT(
        suite,
        dvz_visual_set_target_link_keys(
            mesh, DVZ_SCENE_TARGET_FACE, channel, face_keys, 1) == DVZ_ERROR);
    AT(dvz_visual_set_target_link_keys(
           mesh, DVZ_SCENE_TARGET_FACE, channel, face_keys, 2) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    _dvz_scene_query_timing_enable(scene, true);

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 83, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    DvzSceneQueryTiming timing = {0};
    AT(_dvz_scene_query_timing_get(scene, &timing));
    AT(timing.derived_vertex_count == 6);
    // Upload accounting is self-consistent; byte totals are an implementation detail.
    const uint64_t first_upload_bytes = timing.static_upload_bytes;
    AT(first_upload_bytes > 0);
    AT(timing.retained_resource_bytes == first_upload_bytes);
    AT(timing.static_upload_count == 1);
    AT(timing.submitted_count == 1);
    AT(timing.completed_count == 1);
    AT(timing.failed_count == 0);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 83);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_MESH);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 0);
    AT(query.item_id == 0);
    AT(query.link_key == 0);
    AT(query.link_channel == dvz_link_channel_id(channel));
    AT(!dvz_scene_poll_query(scene, &query));

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 86,
                              .target = DVZ_SCENE_TARGET_FACE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(_dvz_scene_query_timing_get(scene, &timing));
    AT(timing.derived_vertex_count == 6);
    // The same mesh and payload give the same upload volume when the target changes.
    AT(timing.static_upload_bytes == first_upload_bytes);
    AT(timing.retained_resource_bytes == first_upload_bytes);
    AT(timing.static_upload_count == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 86);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_MESH);
    AT(query.resolved_target == DVZ_SCENE_TARGET_FACE);
    AT(query.resolved_id == 1);
    AT(query.face_id == 1);
    AT(query.primitive_id == 1);
    AT(query.link_key == UINT64_C(0xFFFFFFFFFFFFFEC5));
    AT(query.link_channel == dvz_link_channel_id(channel));
    AT(!dvz_scene_poll_query(scene, &query));
    AT(scene->query_executor.query_static_cache_upload_count == 1);

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 87,
                              .target = DVZ_SCENE_TARGET_FACE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(_dvz_scene_query_timing_get(scene, &timing));
    AT(timing.derived_vertex_count == 6);
    // A repeated query reuses retained resources without uploading.
    AT(timing.static_upload_bytes == 0);
    AT(timing.retained_resource_bytes == first_upload_bytes);
    AT(timing.static_upload_count == 0);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.face_id == 1);
    AT(scene->query_executor.query_static_cache_upload_count == 1);

    AT(dvz_visual_set_data(mesh, "position", mesh_pos, 6) == 0);
    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 88,
                              .target = DVZ_SCENE_TARGET_FACE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.face_id == 1);
    AT(scene->query_executor.query_static_cache_upload_count == 2);

    /* The nearer mesh, attached last, wins a FACE query. This single order does not prove depth
     * arbitration; scientific_queries_two_meshes_nearest covers both orders. The nearer mesh has
     * no ITEM capability, so an ITEM query at the same pixel reports it as a blocker instead of
     * leaking the deeper mesh. */
    DvzVisual* overlapping_mesh = dvz_mesh(scene, 0);
    ANN(overlapping_mesh);
    dvz_visual_set_query_capabilities(overlapping_mesh, DVZ_QUERY_CAPABILITY_FACE);
    vec3 near_pos[6] = {0};
    for (uint32_t i = 0; i < 6; i++)
    {
        near_pos[i][0] = mesh_pos[i][0];
        near_pos[i][1] = mesh_pos[i][1];
        near_pos[i][2] = -0.5f;
    }
    DvzVisualDataUpdate near_updates[] = {
        {.attr_name = "position", .data = near_pos, .item_count = 6},
        {.attr_name = "normal", .data = mesh_normals, .item_count = 6},
    };
    AT(dvz_visual_set_data_many(overlapping_mesh, near_updates, 2) == 0);
    AT(dvz_panel_add_visual(panel, overlapping_mesh, NULL) == 0);
    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 89,
                              .target = DVZ_SCENE_TARGET_FACE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 89);
    AT(query.hit);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_id == _scene_visual_public_id(scene, overlapping_mesh));
    AT(query.face_id == 1);
    AT(query.link_key == 0);

    // A second pixel reads the retained slots. Moving the front mesh behind the other
    // invalidates only its geometry. Restore it for the ITEM blocker check below.
    for (uint32_t i = 0; i < 3; i++)
    {
        if (i > 0)
        {
            for (uint32_t j = 0; j < 6; j++)
                near_pos[j][2] = i == 1 ? 0.5f : -0.5f;
            AT(dvz_visual_set_data(overlapping_mesh, "position", near_pos, 6) == DVZ_OK);
        }
        AT(dvz_panel_query_px(
               panel, 16.0, 32.0,
               &(DvzQueryRequest){
                   DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 890 + i,
                   .target = DVZ_SCENE_TARGET_FACE}) == DVZ_OK);
        AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
        AT(_dvz_scene_query_timing_get(scene, &timing));
        AT(timing.static_upload_count == (i == 0 ? 0u : 1u));
        AT(timing.static_upload_bytes == (i == 0 ? 0 : first_upload_bytes));
        AT(dvz_scene_poll_query(scene, &query));
        AT(query.hit && query.face_id == 0);
        AT(query.visual_id == _scene_visual_public_id(scene, i == 1 ? mesh : overlapping_mesh));
    }

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                              .request_id = 90,
                              .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 90);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_TARGET);
    AT(query.visual_id == _scene_visual_public_id(scene, overlapping_mesh));

    AT(dvz_visual_set_target_link_keys(
           mesh, DVZ_SCENE_TARGET_FACE, channel, NULL, 0) == DVZ_OK);
    AT(mesh->face_link_keys == NULL);
    AT(mesh->face_link_key_count == 0);
    AT(mesh->face_link_channel == NULL);
    AT(mesh->link_keys != NULL);
    AT(mesh->link_key_count == 1);
    AT(mesh->link_keys[0] == 0);
    dvz_link_channel_destroy(channel);
    AT(dvz_link_channel_id(channel) == 0);
    AT(mesh->link_channel == NULL);
    AT(mesh->face_link_channel == NULL);
    AT(mesh->link_keys == NULL);

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native image item queries resolve generated image-quad identity.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_image_query_resolves_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 positions[2] = {
        {-0.5f, 0.0f, 0.0f},
        {0.5f, 0.0f, 0.0f},
    };
    vec2 extents[2] = {
        {0.4f, 0.4f},
        {0.4f, 0.4f},
    };
    AT(dvz_visual_set_data(image, "position", positions, 2) == 0);
    AT(dvz_visual_set_data(image, "extent", extents, 2) == 0);
    AT(dvz_panel_add_visual(panel, image, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 48.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 91, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 91);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_IMAGE);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 1);
    AT(query.item_id == 1);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native volume item queries resolve visual identity through proxy geometry.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_query_resolves_item(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_ITEM);
    double bounds_min[3] = {-0.4, -0.4, -0.4};
    double bounds_max[3] = {+0.4, +0.4, +0.4};
    AT(dvz_volume_set_bounds(volume, bounds_min, bounds_max) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 111, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 111);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_VOLUME);
    AT(query.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(query.resolved_id == 0);
    AT(query.item_id == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native volume slice sample queries return scalar values from the GPU.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_query_resolves_sample(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_SAMPLE);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_SLICE) == 0);
    AT(dvz_volume_set_sampling(volume, DVZ_VOLUME_SAMPLING_NEAREST) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint8_t voxels[8] = {128, 128, 128, 128, 128, 128, 128, 128};
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2, .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 112, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 112);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_VOLUME);
    AT(query.resolved_target == DVZ_SCENE_TARGET_SAMPLE);
    AT(query.value_kind == DVZ_QUERY_VALUE_SCALAR);
    AC(query.scalar, 128.0 / 255.0, 1e-3);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native label-volume sample queries return categorical IDs and scale labels.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_query_resolves_label_sample(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_SAMPLE);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_SLICE) == 0);
    AT(dvz_volume_set_sampling(volume, DVZ_VOLUME_SAMPLING_NEAREST) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R16_UINT,
                   .semantic = DVZ_FIELD_SEMANTIC_LABEL,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint16_t voxels[8] = {23, 23, 23, 23, 23, 23, 23, 23};
    AT(dvz_sampled_field_set_data(
        field,
        &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
            .data = voxels,
            .bytes_per_row = 2 * sizeof(uint16_t),
            .rows_per_image = 2,
        }) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);

    DvzScale* scale = dvz_scale(
        scene, &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CATEGORICAL, .label = "regions"});
    ANN(scale);
    DvzScaleCategory category = {
        .category_id = 23,
        .order = 0,
        .label = "region 23",
        .color = {20, 120, 220, 255},
    };
    AT(dvz_scale_set_categories(scale, &category, 1) == DVZ_OK);
    AT(dvz_visual_set_scale(volume, "labels", scale) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 117, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 117);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_VOLUME);
    AT(query.resolved_target == DVZ_SCENE_TARGET_SAMPLE);
    AT(query.value_kind == DVZ_QUERY_VALUE_CATEGORY);
    AT(query.category_id == 23);
    AT(query.scale == scale);
    AT(strcmp(query.label, "region 23") == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Exercise one native label-volume sample query fixture.
 *
 * @param suite the active test suite
 * @param format retained field format
 * @param data label voxel data
 * @param bytes_per_row row stride in bytes
 * @param category_id expected category id
 * @param label expected category label
 * @param request_id query request id
 * @return 0 on success
 */
static int _test_scene_volume_query_label_sample_value(
    TstContext* suite, DvzFieldFormat format, const void* data, uint32_t bytes_per_row,
    DvzCategoryId category_id, const char* label, uint64_t request_id)
{
    ANN(suite);
    ANN(data);
    ANN(label);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_SAMPLE);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_SLICE) == 0);
    AT(dvz_volume_set_sampling(volume, DVZ_VOLUME_SAMPLING_NEAREST) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = format,
                   .semantic = DVZ_FIELD_SEMANTIC_LABEL,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    AT(dvz_sampled_field_set_data(
        field,
        &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
            .data = data,
            .bytes_per_row = bytes_per_row,
            .rows_per_image = 2,
        }) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);

    DvzScale* scale = dvz_scale(
        scene, &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CATEGORICAL, .label = "regions"});
    ANN(scale);
    DvzScaleCategory category = {
        .category_id = category_id,
        .order = 0,
        .label = label,
        .color = {20, 120, 220, 255},
    };
    AT(dvz_scale_set_categories(scale, &category, 1) == DVZ_OK);
    AT(dvz_visual_set_scale(volume, "labels", scale) == 0);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = request_id, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == request_id);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_VOLUME);
    AT(query.resolved_target == DVZ_SCENE_TARGET_SAMPLE);
    AT(query.value_kind == DVZ_QUERY_VALUE_CATEGORY);
    AT(query.category_id == category_id);
    AT(query.scale == scale);
    AT(strcmp(query.label, label) == 0);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Ensure native label-volume sample queries preserve high unsigned R32 labels.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_query_resolves_high_uint_label_sample(
    TstContext* suite, const TstCase* item)
{
    (void)item;
    const uint32_t voxels[8] = {
        UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX,
        UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    return _test_scene_volume_query_label_sample_value(
        suite, DVZ_FIELD_FORMAT_R32_UINT, voxels, 2 * sizeof(uint32_t),
        (DvzCategoryId)UINT32_MAX, "region uint32 max", 118);
}


/**
 * Ensure native label-volume sample queries preserve signed negative R32 labels.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_query_resolves_signed_label_sample(TstContext* suite, const TstCase* item)
{
    (void)item;
    const int32_t voxels[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    return _test_scene_volume_query_label_sample_value(
        suite, DVZ_FIELD_FORMAT_R32_SINT, voxels, 2 * sizeof(int32_t), -1,
        "region negative one", 119);
}



/**
 * Ensure requested rg32 volume sample queries return GPU-computed UVW.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_query_resolves_sample_uvw_profile(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_SAMPLE);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_SLICE) == 0);
    AT(dvz_volume_set_sampling(volume, DVZ_VOLUME_SAMPLING_NEAREST) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint8_t voxels[8] = {128, 128, 128, 128, 128, 128, 128, 128};
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2, .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
               .request_id = 116,
               .target = DVZ_SCENE_TARGET_SAMPLE,
               .profile = DVZ_QUERY_PROFILE_U64_RG32,
           }) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 116);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.profile == DVZ_QUERY_PROFILE_U64_RG32);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_VOLUME);
    AT(query.resolved_target == DVZ_SCENE_TARGET_SAMPLE);
    AT(query.value_kind == DVZ_QUERY_VALUE_SCALAR);
    AC(query.scalar, 128.0 / 255.0, 1e-3);
    AT(query.has_uvw);
    AC(query.uvw[0], 0.5, 0.01);
    AC(query.uvw[1], 0.5, 0.01);
    AC(query.uvw[2], 0.5, 0.01);
    AT(query.resolved_id == 7);
    AT(query.voxel_id == 7);
    AT(query.texel_id == 7);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure deferred volume sample policies stay explicitly unsupported.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_sample_query_rejects_deferred_policies(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_SAMPLE);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_MIP) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint8_t voxels[8] = {128, 128, 128, 128, 128, 128, 128, 128};
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2, .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 113, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 113);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(query.visual_id == _scene_visual_public_id(scene, volume));
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure unsupported volume sample formats stay explicitly unsupported.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_sample_query_rejects_unsupported_format(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_SAMPLE);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_SLICE) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UINT,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint8_t voxels[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2, .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 114, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 114);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(query.visual_id == _scene_visual_public_id(scene, volume));
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure volume sample queries fail explicitly when GPU readback fails.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_volume_sample_query_readback_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* volume = dvz_volume(scene, 0);
    ANN(volume);
    dvz_visual_set_query_capabilities(volume, DVZ_QUERY_CAPABILITY_SAMPLE);
    AT(dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_SLICE) == 0);

    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_R8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_SCALAR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    ANN(field);
    const uint8_t voxels[8] = {128, 128, 128, 128, 128, 128, 128, 128};
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView), .data = voxels, .bytes_per_row = 2, .rows_per_image = 2}) == DVZ_OK);
    AT(dvz_visual_set_field(volume, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, volume, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    scene->test.force_readback_download_failure = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 115, .target = DVZ_SCENE_TARGET_SAMPLE}) == 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 115);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_READBACK_FAILED);
    AT(query.visual_id == _scene_visual_public_id(scene, volume));
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_VOLUME);
    AT(query.resolved_target == DVZ_SCENE_TARGET_SAMPLE);
    AT(query.value_kind == DVZ_QUERY_VALUE_NONE);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native labels queries return signed integer IDs from the rendered labels pass.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_labels_query_resolves_category(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* labels = dvz_labels(scene, 0);
    ANN(labels);
    dvz_visual_set_query_capabilities(labels, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 positions[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    AT(dvz_visual_set_data(labels, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(labels, "texcoords", texcoords, 4) == 0);

    int32_t label_data[4 * 4] = {0};
    label_data[3 * 4 + 1] = -7;
    label_data[3 * 4 + 3] = 17;
    label_data[1 * 4 + 1] = 23;
    label_data[1 * 4 + 3] = 31;
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_R32_SINT,
                   .semantic = DVZ_FIELD_SEMANTIC_LABEL,
                   .width = 4,
                   .height = 4,
                   .depth = 1,
               });
    ANN(field);
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                   .data = label_data,
                   .bytes_per_row = 4 * sizeof(int32_t),
                   .rows_per_image = 4,
               }) == DVZ_OK);
    AT(dvz_visual_set_field(labels, "field", field) == DVZ_OK);
    AT(dvz_labels_set_background(labels, 0) == 0);

    DvzScale* scale = dvz_scale(
        scene, &(DvzScaleDesc){DVZ_STRUCT_INIT_FIELDS(DvzScaleDesc), .kind = DVZ_SCALE_CATEGORICAL, .label = "segments"});
    ANN(scale);
    DvzScaleCategory categories[4] = {
        {.category_id = -7, .order = 0, .label = "negative seven", .color = {255, 0, 0, 255}},
        {.category_id = 17, .order = 1, .label = "seventeen", .color = {0, 255, 0, 255}},
        {.category_id = 23, .order = 2, .label = "twenty three", .color = {0, 0, 255, 255}},
        {.category_id = 31, .order = 3, .label = "thirty one", .color = {255, 255, 0, 255}},
    };
    AT(dvz_scale_set_categories(scale, categories, 4) == DVZ_OK);
    AT(dvz_visual_set_scale(labels, "labels", scale) == 0);
    AT(dvz_panel_add_visual(panel, labels, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 16.0, 16.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 141, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    AT(dvz_panel_query_px(
           panel, 48.0, 16.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 142, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    AT(dvz_panel_query_px(
           panel, 16.0, 48.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 143, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    AT(dvz_panel_query_px(
           panel, 48.0, 48.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 144, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 145, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 5);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 141);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_LABELS);
    AT(query.resolved_target == DVZ_SCENE_TARGET_SEGMENT);
    AT(query.category_id == -7);
    AT(query.value_kind == DVZ_QUERY_VALUE_CATEGORY);
    AT(query.scale == scale);
    AT(strcmp(query.label, "negative seven") == 0);
    AT(query.has_uvw);
    AT(query.uvw[0] > 0.2 && query.uvw[0] < 0.3);
    AT(query.uvw[1] > 0.7 && query.uvw[1] < 0.8);

    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 142);
    AT(query.category_id == 17);
    AT(strcmp(query.label, "seventeen") == 0);

    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 143);
    AT(query.category_id == 23);
    AT(strcmp(query.label, "twenty three") == 0);

    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 144);
    AT(query.category_id == 31);
    AT(strcmp(query.label, "thirty one") == 0);

    AT(dvz_scene_poll_query(scene, &query));
    AT(!query.hit);
    AT(query.request_id == 145);
    AT(query.status == DVZ_QUERY_STATUS_MISS);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Ensure native labels queries preserve high unsigned 32-bit category IDs.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_labels_query_high_unsigned_id(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* labels = dvz_labels(scene, 0);
    ANN(labels);
    dvz_visual_set_query_capabilities(labels, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 positions[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    AT(dvz_visual_set_data(labels, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(labels, "texcoords", texcoords, 4) == 0);

    uint32_t label_data[4 * 4] = {0};
    label_data[3 * 4 + 3] = 4000000000u;
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_R32_UINT,
                   .semantic = DVZ_FIELD_SEMANTIC_LABEL,
                   .width = 4,
                   .height = 4,
                   .depth = 1,
               });
    ANN(field);
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                   .data = label_data,
                   .bytes_per_row = 4 * sizeof(uint32_t),
                   .rows_per_image = 4,
               }) == DVZ_OK);
    AT(dvz_visual_set_field(labels, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, labels, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 48.0, 16.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 145, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit);
    AT(query.request_id == 145);
    AT(query.status == DVZ_QUERY_STATUS_HIT);
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_LABELS);
    AT(query.category_id == 4000000000LL);
    AT(query.value_kind == DVZ_QUERY_VALUE_CATEGORY);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Ensure labels queries reject visuals without a queryable label field explicitly.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_labels_query_rejects_missing_field(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* labels = dvz_labels(scene, 0);
    ANN(labels);
    dvz_visual_set_query_capabilities(labels, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_panel_add_visual(panel, labels, NULL) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 146, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, (DvzDrp2Runtime*)scene, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 146);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(query.visual_id == _scene_visual_public_id(scene, labels));
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure labels query rejects non-integer label field formats explicitly.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_labels_query_rejects_unsupported_format(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* labels = dvz_labels(scene, 0);
    ANN(labels);
    dvz_visual_set_query_capabilities(labels, DVZ_QUERY_CAPABILITY_ITEM);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_R32_FLOAT,
                   .semantic = DVZ_FIELD_SEMANTIC_LABEL,
                   .width = 2,
                   .height = 2,
                   .depth = 1,
               });
    ANN(field);
    _visual_family_state(labels)->field = field;
    AT(dvz_panel_add_visual(panel, labels, NULL) == 0);

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 153, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    AT(dvz_figure_process_queries(figure, NULL, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 153);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(query.visual_id == _scene_visual_public_id(scene, labels));
    AT(query.value_kind == DVZ_QUERY_VALUE_NONE);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Ensure labels queries fail explicitly when GPU readback fails.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_scene_labels_query_readback_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    scene->test.force_readback_download_failure = true;
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* labels = dvz_labels(scene, 0);
    ANN(labels);
    dvz_visual_set_query_capabilities(labels, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 positions[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    AT(dvz_visual_set_data(labels, "position", positions, 4) == 0);
    AT(dvz_visual_set_data(labels, "texcoords", texcoords, 4) == 0);

    int32_t label_data[4 * 4] = {0};
    label_data[3 * 4 + 3] = 17;
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_2D,
                   .format = DVZ_FIELD_FORMAT_R32_SINT,
                   .semantic = DVZ_FIELD_SEMANTIC_LABEL,
                   .width = 4,
                   .height = 4,
                   .depth = 1,
               });
    ANN(field);
    AT(dvz_sampled_field_set_data(
        field, &(DvzFieldDataView){DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
                   .data = label_data,
                   .bytes_per_row = 4 * sizeof(int32_t),
                   .rows_per_image = 4,
               }) == DVZ_OK);
    AT(dvz_visual_set_field(labels, "field", field) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, labels, NULL) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 48.0, 16.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 147, .target = DVZ_SCENE_TARGET_SEGMENT}) == 0);
    AT_EXPECTED_ERROR_STRICT(suite, dvz_figure_process_queries(figure, runtime, &caps) == 1);

    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 147);
    AT(!query.hit);
    AT(query.status == DVZ_QUERY_STATUS_READBACK_FAILED);
    AT(query.visual_id == _scene_visual_public_id(scene, labels));
    AT(query.visual_family == DVZ_SCENE_VISUAL_FAMILY_LABELS);
    AT(!dvz_scene_poll_query(scene, &query));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_scene_query_processes_item_and_pixel_results(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzScene* scene = dvz_scene();
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    ANN(figure);
    DvzPanel* panel = dvz_panel(
        figure, &(DvzPanelDesc){.x = 0.0f, .y = 0.0f, .width = 1.0f, .height = 1.0f});
    ANN(panel);

    DvzVisual* points = dvz_point(scene, 0);
    ANN(points);
    dvz_visual_set_query_capabilities(points, DVZ_QUERY_CAPABILITY_ITEM);
    vec3 point_pos[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor point_color[1] = {{255, 255, 0, 255}};
    float point_size[1] = {24.0f};
    AT(dvz_visual_set_data(points, "position", point_pos, 1) == 0);
    AT(dvz_visual_set_data(points, "color", point_color, 1) == 0);
    AT(dvz_visual_set_data(points, "size", point_size, 1) == 0);
    AT(dvz_panel_add_visual(panel, points, NULL) == 0);

    DvzVisual* image = dvz_image(scene, 0);
    ANN(image);
    dvz_visual_set_query_capabilities(image, DVZ_QUERY_CAPABILITY_PIXEL);
    vec3 image_pos[4] = {
        {-1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},
        {1.0f, -1.0f, 0.0f},
        {1.0f, 1.0f, 0.0f},
    };
    vec2 texcoords[4] = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
    };
    uint8_t pixels[4 * 4 * 4] = {0};
    for (uint32_t i = 0; i < 16; i++)
    {
        pixels[4 * i + 0] = 255;
        pixels[4 * i + 3] = 255;
    }
    AT(dvz_visual_set_data(image, "position", image_pos, 4) == 0);
    AT(dvz_visual_set_data(image, "texcoords", texcoords, 4) == 0);
    AT(_scene_visual_set_texture_rgba8(image, (const uint8_t*)pixels, 4, 4, 4u * 4u * 4u) == 0);
    AT(dvz_panel_add_visual(panel, image, &(DvzVisualAttachDesc){DVZ_STRUCT_INIT_FIELDS(DvzVisualAttachDesc), .z_layer = -1}) == 0);

    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);

    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;

    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 101, .target = DVZ_SCENE_TARGET_ITEM}) == 0);
    AT(dvz_panel_query_px(
           panel, 32.0, 32.0,
           &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 102, .target = DVZ_SCENE_TARGET_PIXEL}) == 0);
    AT(dvz_figure_process_queries(figure, runtime, &caps) == 2);

    DvzQueryResult item_result = {0};
    DvzQueryResult pixel = {0};
    AT(dvz_scene_poll_query(scene, &item_result));
    AT(dvz_scene_poll_query(scene, &pixel));
    AT(item_result.hit);
    AT(item_result.request_id == 101);
    AT(item_result.visual_family == DVZ_SCENE_VISUAL_FAMILY_POINT);
    AT(item_result.resolved_target == DVZ_SCENE_TARGET_ITEM);
    AT(item_result.item_id == 0);
    AT(pixel.hit);
    AT(pixel.request_id == 102);
    AT(pixel.visual_family == DVZ_SCENE_VISUAL_FAMILY_IMAGE);
    AT(pixel.resolved_target == DVZ_SCENE_TARGET_PIXEL);
    AT(pixel.value_kind == DVZ_QUERY_VALUE_VEC4);
    AT(pixel.vector[0] > 0.9);
    AT(pixel.vector[1] < 0.1);
    AT(pixel.vector[2] < 0.1);
    AT(pixel.vector[3] > 0.9);
    AT(!dvz_scene_poll_query(scene, &pixel));

    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Register scene query tests.
 *
 * @param suite the active test suite
 * @return 0 on success
 */
/**
 * Prove composed scientific queries use GPU depth through retained identity and geometry changes.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_scene_query_scientific_composition(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);
    DvzGpuCtxConfig config = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true, .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&config, &features);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&config);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzVisual* mesh_a = dvz_mesh(scene, 0);
    DvzVisual* mesh_b = dvz_mesh(scene, 0);
    DvzGeometry* geometry = dvz_geometry(4, 6);
    dvec3 positions[4] = {{-.8, -.8, .2}, {-.8, .8, .2}, {.8, -.8, .2}, {.8, .8, .2}};
    DvzIndex indices[6] = {0, 1, 2, 2, 1, 3};
    memcpy(geometry->positions, positions, sizeof(positions));
    memcpy(geometry->indices, indices, sizeof(indices));
    for (uint32_t i = 0; i < 4; i++)
        geometry->colors[i] = dvz_color_rgba(255, 255, 255, 255);
    AT(dvz_mesh_set_geometry(mesh_a, geometry) == DVZ_OK);
    for (uint32_t i = 0; i < 4; i++)
        geometry->positions[i][2] = 0;
    AT(dvz_mesh_set_geometry(mesh_b, geometry) == DVZ_OK);
    uint64_t mesh_b_id = _scene_visual_public_id(scene, mesh_b);
    uint64_t index_id = _visual_family_state(mesh_b)->buffer->id;
    dvz_visual_set_query_capabilities(mesh_a, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE);
    dvz_visual_set_query_capabilities(mesh_b, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE);
    AT(dvz_panel_add_visual(panel, mesh_a, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, mesh_b, NULL) == DVZ_OK);
    DvzLinkChannel* channel = dvz_link_channel(scene, "scientific");
    uint64_t keys[2] = {315, UINT64_C(0xFFFFFFFFFFFFFEC5)};
    AT(dvz_visual_set_target_link_keys(mesh_b, DVZ_SCENE_TARGET_FACE, channel, keys, 2) == DVZ_OK);
    DvzDrp2RuntimeConfig runtime_config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_config);
    DvzQueryRequest request = dvz_query_request();
    request.target = DVZ_SCENE_TARGET_FACE;
    _dvz_scene_query_timing_enable(scene, true);
    DvzQueryResult result = {0};
    for (uint32_t reverse = 0; reverse < 2; reverse++)
    {
        AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
        AT(result.hit && result.visual_id == mesh_b_id && result.face_id == 1);
        AT(result.link_key == keys[1]);
        AT(scene->query_executor.last_timing.submitted_count == 1);
        AT(scene->query_executor.runtime_create_count == 1);
        DvzPanelAttach swapped = panel->visuals[0];
        panel->visuals[0] = panel->visuals[1];
        panel->visuals[1] = swapped;
    }
    uint32_t resource_count = scene->query_executor.emitter->resources.count;
    uint32_t object_count = scene->query_executor.emitter->objects.count;
    for (uint32_t repeat = 0; repeat < 16; repeat++)
    {
        AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
        AT(result.hit && result.visual_id == mesh_b_id && result.link_key == keys[1]);
        AT(scene->query_executor.emitter->resources.count == resource_count);
        AT(scene->query_executor.emitter->objects.count == object_count);
        AT(scene->query_executor.last_timing.submitted_count == 1);
    }
    keys[1] = UINT64_C(0x8000000000000001);
    AT(dvz_visual_set_target_link_keys(mesh_b, DVZ_SCENE_TARGET_FACE, channel, keys, 2) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.link_key == keys[1]);
    AT(dvz_scene_buffer_set_data(_visual_family_state(mesh_b)->buffer, NULL, 0) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == _scene_visual_public_id(scene, mesh_a));
    AT(dvz_scene_buffer_set_data(_visual_family_state(mesh_a)->buffer, NULL, 0) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_MISS);
    AT(dvz_mesh_set_geometry(mesh_b, geometry) == DVZ_OK);
    AT(_visual_family_state(mesh_b)->buffer->id == index_id);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == mesh_b_id && result.link_key == keys[1]);
    DvzGeometry* smaller = dvz_geometry(3, 3);
    for (uint32_t i = 0; i < 3; i++)
    {
        memcpy(smaller->positions[i], geometry->positions[indices[i + 3]], sizeof(dvec3));
        smaller->indices[i] = i;
        smaller->colors[i] = dvz_color_rgba(255, 255, 255, 255);
    }
    AT(dvz_mesh_set_geometry(mesh_b, smaller) == DVZ_OK);
    AT(dvz_visual_set_target_link_keys(mesh_b, DVZ_SCENE_TARGET_FACE, channel, &keys[1], 1) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == mesh_b_id && result.face_id == 0 && result.link_key == keys[1]);
    DvzGeometry empty = {0};
    AT(dvz_mesh_set_geometry(mesh_b, &empty) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_MISS);
    AT(dvz_mesh_set_geometry(mesh_b, geometry) == DVZ_OK);
    AT(dvz_visual_set_target_link_keys(mesh_b, DVZ_SCENE_TARGET_FACE, channel, keys, 2) == DVZ_OK);
    mat4 transform = GLM_MAT4_IDENTITY_INIT;
    transform[3][0] = 2;
    AT(dvz_visual_set_transform(mesh_b, transform) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(!result.hit);
    transform[3][0] = 0;
    AT(dvz_visual_set_transform(mesh_b, transform) == DVZ_OK);
    AT(dvz_visual_set_visible(mesh_b, false) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(!result.hit);
    AT(dvz_visual_set_visible(mesh_b, true) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.link_key == keys[1]);

    DvzVisual* point = dvz_point(scene, 0);
    DvzVisual* sphere = dvz_sphere(scene, 0);
    vec3 item_position[1] = {{.5f, 0, -.4f}};
    DvzColor item_color[1] = {{255, 0, 0, 255}};
    float point_size[1] = {12}, sphere_size[1] = {.1f};
    DvzVisualDataUpdate updates[3] = {
        {.attr_name = "position", .data = item_position, .item_count = 1},
        {.attr_name = "color", .data = item_color, .item_count = 1},
        {.attr_name = "size", .data = point_size, .item_count = 1},
    };
    AT(dvz_visual_set_data_many(point, updates, 3) == DVZ_OK);
    item_position[0][2] = -.2f;
    updates[2].data = sphere_size;
    AT(dvz_visual_set_data_many(sphere, updates, 3) == DVZ_OK);
    dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM);
    dvz_visual_set_query_capabilities(sphere, DVZ_QUERY_CAPABILITY_ITEM);
    AT(dvz_panel_add_visual(panel, point, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == DVZ_OK);
    AT(dvz_visual_set_link_keys(point, channel, &keys[0], 1) == DVZ_OK);
    AT(dvz_visual_set_link_keys(sphere, channel, &keys[1], 1) == DVZ_OK);
    request.target = DVZ_SCENE_TARGET_ITEM;
    for (uint32_t reverse = 0; reverse < 2; reverse++)
    {
        AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
        AT(result.hit && result.visual_id == _scene_visual_public_id(scene, point));
        AT(result.item_id == 0 && result.link_key == keys[0]);
        DvzPanelAttach swapped = panel->visuals[2];
        panel->visuals[2] = panel->visuals[3];
        panel->visuals[3] = swapped;
    }
    DvzVisualDataUpdate cleared[3] = {
        {.attr_name = "position"}, {.attr_name = "color"}, {.attr_name = "size"},
    };
    AT(dvz_visual_set_data_many(point, cleared, 3) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == _scene_visual_public_id(scene, sphere));
    item_position[0][2] = -.4f;
    updates[2].data = point_size;
    AT(dvz_visual_set_data_many(point, updates, 3) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == _scene_visual_public_id(scene, point));
    AT(result.item_id == 0 && result.link_key == keys[0]);
    AT(dvz_visual_set_visible(point, false) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == _scene_visual_public_id(scene, sphere));
    AT(result.item_id == 0 && result.link_key == keys[1]);
    AT(dvz_visual_set_visible(sphere, false) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == mesh_b_id);
    scene->test.force_readback_download_failure = true;
    AT_EXPECTED_ERROR_STRICT(suite, dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_READBACK_FAILED);
    scene->test.force_readback_download_failure = false;
    DvzSampledField* sampled = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
            .dim = DVZ_FIELD_DIM_2D, .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
            .semantic = DVZ_FIELD_SEMANTIC_COLOR, .width = 1, .height = 1, .depth = 1});
    AT(dvz_visual_set_field(mesh_b, "texture", sampled) == DVZ_OK);
    DvzAlphaMode excluded[] = {DVZ_ALPHA_OPAQUE, DVZ_ALPHA_MASK, DVZ_ALPHA_BLENDED, DVZ_ALPHA_WBOIT};
    for (uint32_t i = 0; i < 4; i++)
    {
        AT(dvz_visual_set_alpha_mode(mesh_b, excluded[i]) == DVZ_OK);
        AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
        AT(!result.hit && result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
        AT(dvz_visual_set_visible(mesh_a, false) == DVZ_OK);
        AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
        AT(!result.hit && result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
        AT(dvz_visual_set_visible(mesh_a, true) == DVZ_OK);
    }
    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_geometry_destroy(smaller);
    dvz_geometry_destroy(geometry);
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Reject unavailable or oversized query input ranges before token mapping or geometry allocation.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_scene_query_dense_inputs_no_phantom(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzScene* scene = dvz_scene();
    DvzVisual* point = dvz_point(scene, 0);
    vec3 position[1] = {{0, 0, 0}};
    AT(dvz_visual_set_data(point, "position", position, 1) == DVZ_OK);
    DvzPendingQueryRequest pending = {0};
    pending.request.target = DVZ_SCENE_TARGET_ITEM;
    const DvzSceneQueryFamilyOps* point_ops = _dvz_scene_query_point_ops();
    DvzQueryStatus status = DVZ_QUERY_STATUS_MISS;
    DvzVisualAttr* positions = &point->attrs[_attr_index(point, "position")];
    void* payload = positions->data;
    positions->data = NULL;
    AT(!point_ops->identity_supported(point));
    AT(point_ops->reject_unsupported(point, &pending.request, &status));
    AT(status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    positions->data = payload;

    DvzVisual* mesh = dvz_mesh(scene, 0);
    DvzGeometry* geometry = dvz_geometry(3, 3);
    for (uint32_t i = 0; i < 3; i++)
        geometry->indices[i] = i;
    AT(dvz_mesh_set_geometry(mesh, geometry) == DVZ_OK);
    mat4 transform = GLM_MAT4_IDENTITY_INIT;
    AT(dvz_visual_set_data(mesh, "instance_transform", transform, 1) == DVZ_OK);
    const DvzSceneQueryFamilyOps* mesh_ops = _dvz_scene_query_mesh_ops();
    DvzVisualAttr* transforms = &mesh->attrs[_attr_index(mesh, "instance_transform")];
    transforms->item_count = (uint64_t)UINT32_MAX + 1;
    AT(!mesh_ops->identity_supported(mesh));
    pending.request.target = DVZ_SCENE_TARGET_FACE;
    AT(mesh_ops->reject_unsupported(mesh, &pending.request, &status));
    transforms->item_count = 1;
    DvzSceneBuffer* index = _visual_family_state(mesh)->buffer;
    payload = index->data;
    index->data = NULL;
    AT(!mesh_ops->identity_supported(mesh));
    AT(mesh_ops->reject_unsupported(mesh, &pending.request, &status));
    AT(status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    index->data = payload;
    uint64_t size = index->desc.byte_size;
    index->desc.byte_size = 0;
    // A bound but empty index buffer is supported empty geometry, not an unsupported input.
    AT(mesh_ops->identity_supported(mesh));
    uint32_t count = UINT32_MAX;
    AT(_scene_mesh_visual_query_target_count(mesh, DVZ_SCENE_TARGET_FACE, &count) && count == 0);
    index->desc.byte_size = size;
    dvz_geometry_destroy(geometry);
    dvz_scene_destroy(scene);
    return 0;
}


/**
 * Render a normal scene frame and read its center pixel independently of identity queries.
 *
 * @param runtime retained normal-render runtime
 * @param figure figure to render
 * @param color output center RGBA pixel
 * @return whether rendering and readback succeeded
 */
static bool _query_test_center_pixel(DvzDrp2Runtime* runtime, DvzFigure* figure, uint8_t color[4])
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.color_target_format = DVZ_FORMAT_R8G8B8A8_UNORM;
    cfg.target_width = 64;
    cfg.target_height = 64;
    DvzDrp2CommandStream* frame = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    if (frame == NULL)
        return false;
    uint64_t target = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(frame); i++)
    {
        const DvzDrp2Command* command = dvz_drp2_stream_get(frame, i);
        if (command->type == DVZ_DRP2_COMMAND_BEGIN_RENDER_PASS)
            target = command->u.begin_render_pass.texture_id;
    }
    bool ok = runtime != NULL && target != 0 && dvz_drp2_runtime_execute(runtime, frame).ok;
    DvzDrp2CommandStream* copy = dvz_drp2_stream();
    uint8_t pixels[64 * 64 * 4] = {0};
    ok = ok && copy != NULL &&
         dvz_drp2_stream_create_buffer(
             copy, 9201, sizeof(pixels),
             DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ) &&
         dvz_drp2_stream_begin_command_encoder(copy, 9202) &&
         dvz_drp2_stream_copy_texture_to_buffer(copy, 9202, target, 9201, 0, 64, 64, 64 * 4, 64) &&
         dvz_drp2_stream_finish_command_encoder(copy, 9202, 9203) &&
         dvz_drp2_stream_queue_submit(copy, 9203, 9204) &&
         dvz_drp2_runtime_execute(runtime, copy).ok &&
         dvz_drp2_runtime_download_buffer(runtime, 9201, 0, sizeof(pixels), pixels);
    if (ok)
        memcpy(color, &pixels[4 * (32 * 64 + 32)], 4);
    _test_scene_stream_destroy(copy);
    _test_scene_stream_destroy(frame);
    return ok;
}


/**
 * Verify GPU face/depth payloads track the winning visible mesh in both projection modes.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_scene_query_mesh_gpu_depth(TstContext* suite, const TstCase* item)
{
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);
    DvzGpuCtxConfig config = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true, .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&config, &features);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&config);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    DvzDrp2RuntimeConfig runtime_config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_config);
    ANN(runtime);
    for (uint32_t orthographic = 0; orthographic < 2; orthographic++)
    {
        DvzScene* scene = dvz_scene();
        DvzFigure* figure = dvz_figure(scene, 160, 120, 0);
        DvzPanel* panel = dvz_panel_full(figure);
        DvzCameraDesc camera = dvz_camera_desc();
        glm_vec3_copy((vec3){0, 0, 3}, camera.view.eye);
        glm_vec3_zero(camera.view.target);
        glm_vec3_copy((vec3){0, 1, 0}, camera.view.up);
        camera.projection.type = orthographic ? DVZ_CAMERA_ORTHOGRAPHIC : DVZ_CAMERA_PERSPECTIVE;
        camera.projection.fov_y = 0.8f;
        camera.projection.near_clip = 0.1f;
        camera.projection.far_clip = 20.0f;
        AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
        DvzVisual* front = dvz_mesh(scene, 0);
        DvzVisual* back = dvz_mesh(scene, 0);
        vec3 positions[6] = {
            {-1, -1, 0}, {-1, 1, 0}, {1, -1, 0},
            {1, -1, 0}, {-1, 1, 0}, {1, 1, 0},
        };
        DvzColor colors[6];
        vec2 fragment_clip[6];
        for (uint32_t i = 0; i < 6; i++)
        {
            colors[i] = dvz_color_rgba(255, 255, 255, 255);
            glm_vec2_copy((vec2){1, 1}, fragment_clip[i]);
        }
        DvzVisualDataUpdate updates[] = {
            {.attr_name = "position", .data = positions, .item_count = 6},
            {.attr_name = "color", .data = colors, .item_count = 6},
        };
        AT(dvz_visual_set_data_many(front, updates, 2) == DVZ_OK);
        AT(dvz_visual_set_data_many(back, updates, 2) == DVZ_OK);
        AT(dvz_mesh_set_fragment_clip(front, (const vec2*)fragment_clip, 6) == DVZ_OK);
        mat4 transform = GLM_MAT4_IDENTITY_INIT;
        transform[3][0] = 0.15f;
        transform[3][2] = 0.5f;
        AT(dvz_visual_set_transform(front, transform) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(front, DVZ_QUERY_CAPABILITY_FACE) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(back, DVZ_QUERY_CAPABILITY_FACE) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, front, NULL) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, back, NULL) == DVZ_OK);
        uint64_t front_id = _scene_visual_public_id(scene, front);
        uint64_t back_id = _scene_visual_public_id(scene, back);
        DvzMVP mvp = {0};
        _scene_panel_apply_mvp(panel, &mvp);
        vec4 clip = {0};
        glm_mat4_mulv(mvp.view, (vec4){0.2f, 0.1f, 0.5f, 1}, clip);
        glm_mat4_mulv(mvp.proj, clip, clip);
        double x = (1 + clip[0] / clip[3]) * 80;
        double y = (1 - clip[1] / clip[3]) * 60;
        // Common shader mapping converts projection NDC [-1,1] into GPU depth [0,1].
        double expected_depth = 0.5 * (clip[2] / clip[3] + 1);
        DvzQueryRequest request = dvz_query_request();
        request.target = DVZ_SCENE_TARGET_FACE;
        request.profile = DVZ_QUERY_PROFILE_U64_RG32;
        DvzQueryResult result = {0};
        for (uint32_t reverse = 0; reverse < 2; reverse++)
        {
            AT(dvz_panel_query_now_px(panel, runtime, x, y, &request, &result) == DVZ_OK);
            AT(result.status == DVZ_QUERY_STATUS_HIT && result.visual_id == front_id);
            AT(result.has_depth);
            AC(result.depth, expected_depth, 2e-6);
            DvzPanelAttach swapped = panel->visuals[0];
            panel->visuals[0] = panel->visuals[1];
            panel->visuals[1] = swapped;
        }
        // Both directions of an R32/RG32 schema change must use the correct attachment format.
        request.profile = DVZ_QUERY_PROFILE_U32_R32;
        AT(dvz_panel_query_now_px(panel, runtime, x, y, &request, &result) == DVZ_OK);
        AT(result.hit && !result.has_depth && result.visual_id == front_id);
        request.profile = DVZ_QUERY_PROFILE_U64_RG32;
        AT(dvz_panel_query_now_px(panel, runtime, x, y, &request, &result) == DVZ_OK);
        AT(result.has_depth);
        AC(result.depth, expected_depth, 2e-6);
        // A fully clipped nearer surface must leave the farther GPU depth in the payload.
        for (uint32_t i = 0; i < 6; i++)
            fragment_clip[i][0] = -1;
        AT(dvz_mesh_set_fragment_clip(front, (const vec2*)fragment_clip, 6) == DVZ_OK);
        AT(dvz_panel_query_now_px(panel, runtime, x, y, &request, &result) == DVZ_OK);
        AT(result.hit && result.visual_id == back_id && result.has_depth);
        AT(result.depth > expected_depth);
        for (uint32_t i = 0; i < 6; i++)
        {
            fragment_clip[i][0] = 1;
            colors[i].a = 0;
        }
        AT(dvz_mesh_set_fragment_clip(front, (const vec2*)fragment_clip, 6) == DVZ_OK);
        AT(dvz_visual_set_data(front, "color", colors, 6) == DVZ_OK);
        AT(dvz_panel_query_now_px(panel, runtime, x, y, &request, &result) == DVZ_OK);
        AT(result.hit && result.visual_id == back_id && result.has_depth);
        for (uint32_t i = 0; i < 6; i++)
            colors[i].a = 255;
        AT(dvz_visual_set_data(front, "color", colors, 6) == DVZ_OK);
        // Hide the back mesh to exercise the single-family path and its cached uploads.
        AT(dvz_visual_set_visible(back, false) == DVZ_OK);
        for (uint32_t repeat = 0; repeat < 2; repeat++)
        {
            AT(dvz_panel_query_now_px(panel, runtime, x, y, &request, &result) == DVZ_OK);
            AT(result.hit && result.visual_id == front_id && result.has_depth);
            AC(result.depth, expected_depth, 2e-6);
        }
        // Navigation includes context meshes without making them public semantic pick targets.
        AT(dvz_visual_set_query_capabilities(front, 0) == DVZ_OK);
        AT(dvz_panel_query_now_px(panel, runtime, x, y, &request, &result) == DVZ_OK);
        AT(!result.hit && result.status == DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL);
        DvzPendingQueryRequest pending = {
            .panel = panel, .x = x, .y = y, .request = request, .navigation_depth = true,
        };
        DvzCapabilitySnapshot caps = dvz_capability_snapshot();
        AT(_dvz_scene_query_process_pending(
            figure, runtime, &scene->query_executor, &caps, &pending, &result));
        AT(result.hit && result.visual_id == front_id && result.has_depth);
        AC(result.depth, expected_depth, 2e-6);
        AT(dvz_visual_set_visible(back, true) == DVZ_OK);
        AT(dvz_visual_set_query_capabilities(back, 0) == DVZ_OK);
        AT(_dvz_scene_query_process_pending(
            figure, runtime, &scene->query_executor, &caps, &pending, &result));
        AT(result.hit && result.visual_id == front_id && result.has_depth);
        AC(result.depth, expected_depth, 2e-6);
        dvz_scene_destroy(scene);
    }
    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Drive the actual private GPU-depth pan bridge and reproject the grabbed surface.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_scene_query_mesh_depth_drives_pan(TstContext* suite, const TstCase* item)
{
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);
    DvzGpuCtxConfig config = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true, .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&config, &features);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&config);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    DvzDrp2RuntimeConfig runtime_config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_config);
    ANN(runtime);
    const float dollies[] = {0, 1, 2, 3.1f};
    for (uint32_t scenario = 0; scenario < 2; scenario++)
    {
        for (uint32_t zoom_index = 0; zoom_index < 4; zoom_index++)
        {
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, 400, 300, 0);
            DvzPanel* panel = dvz_panel_full(figure);
            DvzCameraDesc camera = dvz_camera_desc();
            glm_vec3_copy((vec3){0, 0, 3}, camera.view.eye);
            glm_vec3_zero(camera.view.target);
            glm_vec3_copy((vec3){0, 1, 0}, camera.view.up);
            camera.projection.type = scenario ? DVZ_CAMERA_ORTHOGRAPHIC : DVZ_CAMERA_PERSPECTIVE;
            camera.projection.fov_y = 0.72f;
            camera.projection.ortho_height = 4;
            camera.projection.near_clip = 0.01f;
            camera.projection.far_clip = 100;
            AT(dvz_panel_set_camera_desc(panel, &camera) == DVZ_OK);
            DvzController* controller = dvz_arcball(scene, NULL);
            DvzArcball* arcball = dvz_controller_arcball(controller);
            AT(dvz_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ) == DVZ_OK);
            AT(dvz_arcball_zoom(arcball, expf(dollies[zoom_index])) == DVZ_OK);
            DvzInputRouter* router = dvz_input_router();
            AT(dvz_panel_connect_input(panel, router) == DVZ_OK);
            float surface_z = zoom_index == 3 ? -0.5f : 0.5f;
            vec3 positions[6] = {
                {-1, -1, surface_z}, {-1, 1, surface_z}, {1, -1, surface_z},
                {1, -1, surface_z}, {-1, 1, surface_z}, {1, 1, surface_z},
            };
            DvzColor colors[6];
            for (uint32_t i = 0; i < 6; i++)
                colors[i] = dvz_color_rgba(255, 255, 255, 100);
            DvzVisualDataUpdate updates[] = {
                {.attr_name = "position", .data = positions, .item_count = 6},
                {.attr_name = "color", .data = colors, .item_count = 6},
            };
            DvzVisual* surface = dvz_mesh(scene, 0);
            AT(dvz_visual_set_data_many(surface, updates, 2) == DVZ_OK);
            AT(dvz_visual_set_alpha_mode(surface, DVZ_ALPHA_WBOIT) == DVZ_OK);
            AT(dvz_visual_set_query_capabilities(surface, 0) == DVZ_OK);
            AT(dvz_panel_add_visual(panel, surface, NULL) == DVZ_OK);
            // A second context surface exercises composed GPU depth without semantic capabilities.
            for (uint32_t i = 0; i < 6; i++)
                positions[i][2] = -1;
            DvzVisual* back = dvz_mesh(scene, 0);
            AT(dvz_visual_set_data_many(back, updates, 2) == DVZ_OK);
            AT(dvz_visual_set_query_capabilities(back, 0) == DVZ_OK);
            AT(dvz_panel_add_visual(panel, back, NULL) == DVZ_OK);
            vec3 anchor = {0, 0, surface_z};
            DvzMVP before = {0};
            _scene_panel_apply_mvp(panel, &before);
            double before_x = 0, before_y = 0;
            AT(_test_query_project_visible(&before, anchor, 400, 300, &before_x, &before_y));
            DvzInputEvent event = {0};
            event.type = DVZ_INPUT_EVENT_POINTER;
            event.content.pointer.type = DVZ_POINTER_EVENT_PRESS;
            event.content.pointer.button = DVZ_POINTER_BUTTON_RIGHT;
            glm_vec2_copy((vec2){(float)before_x, (float)before_y}, event.content.pointer.pos);
            dvz_input_emit_event(router, &event);
            AT(scene->pending_query_count == 0 && !arcball->pan_depth_pending);
            event.content.pointer.type = DVZ_POINTER_EVENT_DRAG_START;
            dvz_input_emit_event(router, &event);
            AT(scene->pending_query_count == 1 && arcball->pan_depth_pending);
            event.content.pointer.type = DVZ_POINTER_EVENT_DRAG;
            event.content.pointer.content.d.is_press_valid = true;
            glm_vec2_copy((vec2){(float)before_x, (float)before_y},
                          event.content.pointer.content.d.press_pos);
            for (uint32_t part = 1; part <= 2; part++)
            {
                glm_vec2_copy((vec2){20.0f * part, -15.0f * part},
                              event.content.pointer.content.d.shift);
                event.content.pointer.pos[0] = (float)before_x + 20.0f * part;
                event.content.pointer.pos[1] = (float)before_y - 15.0f * part;
                dvz_input_emit_event(router, &event);
                AC(arcball->pan[0], 0, 1e-6f);
                AC(arcball->pan[1], 0, 1e-6f);
            }
            // Queue an unrelated public result after the private request; it must remain pollable.
            DvzQueryRequest public_request = dvz_query_request();
            public_request.request_id = 987;
            public_request.target = DVZ_SCENE_TARGET_ITEM;
            AT(dvz_panel_query_px(panel, 5, 5, &public_request) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, NULL) == 2);
            AT(!arcball->pan_depth_pending && arcball->pan_plane_active);
            DvzMVP after = {0};
            _scene_panel_apply_mvp(panel, &after);
            double after_x = 0, after_y = 0;
            AT(_test_query_project_visible(&after, anchor, 400, 300, &after_x, &after_y));
            AC(after_x - before_x, 40, 2e-3);
            AC(after_y - before_y, -30, 2e-3);
            DvzQueryResult public_result = {0};
            AT(dvz_scene_poll_query(scene, &public_result));
            AT(public_result.request_id == 987);
            AT(public_result.status == DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL);
            AT(!dvz_scene_poll_query(scene, &public_result));
            event.content.pointer.type = DVZ_POINTER_EVENT_DRAG_STOP;
            dvz_input_emit_event(router, &event);
            AT(!arcball->pan_plane_active);
            dvz_scene_destroy(scene);
            dvz_input_router_destroy(router);
        }
    }
    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Verify optional mesh color and public point/pixel size aliases reach canonical GPU query inputs.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_scene_query_optional_color_and_size_aliases(TstContext* suite, const TstCase* item)
{
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);
    DvzGpuCtxConfig config = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true,
        .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&config, &features);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&config);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    DvzDrp2RuntimeConfig runtime_config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_config);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzVisual* mesh = dvz_mesh(scene, 0);
    vec3 positions[6] = {
        {-.8f, -.8f, 0}, {-.8f, .8f, 0}, {.8f, -.8f, 0},
        {.8f, -.8f, 0},  {-.8f, .8f, 0}, {.8f, .8f, 0},
    };
    DvzIndex indices[6] = {0, 1, 2, 3, 4, 5};
    AT(dvz_visual_set_data(mesh, "position", positions, 6) == DVZ_OK);
    DvzSceneBuffer* index = dvz_scene_buffer(
        scene, &(DvzSceneBufferDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSceneBufferDesc),
                   .usage = DVZ_SCENE_BUFFER_USAGE_INDEX, .stride = sizeof(DvzIndex)});
    AT(dvz_scene_buffer_set_data(index, indices, sizeof(indices)) == DVZ_OK);
    AT(dvz_visual_set_buffer(mesh, "index", index) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(mesh, DVZ_QUERY_CAPABILITY_FACE) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
    // Only positions and indices were authored; the renderer's canonical white color is retained.
    DvzVisualDataView color_view = {0};
    AT(dvz_visual_data(mesh, "color", &color_view) == DVZ_OK);
    AT(_visual_family_state(mesh)->mesh_default_color);
    AT(color_view.item_count == 6 && color_view.item_size == sizeof(DvzColor));
    const DvzColor* colors = color_view.data;
    for (uint32_t i = 0; i < 6; i++)
        AT(colors[i].a == 255);
    AT(_attr_index(mesh, "normal") < 0);
    DvzQueryRequest request = dvz_query_request();
    request.target = DVZ_SCENE_TARGET_FACE;
    DvzQueryResult result = {0};
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.face_id == 1);
    uint8_t rendered[4] = {0};
    AT(_query_test_center_pixel(runtime, figure, rendered));
    AT(rendered[0] > 200 && rendered[1] > 200 && rendered[2] > 200);
    // Shrink and restore the generated color together with an uncolored mesh's positions.
    AT(dvz_visual_set_data(mesh, "position", &positions[3], 3) == DVZ_OK);
    AT(dvz_scene_buffer_set_data(index, indices, 3 * sizeof(DvzIndex)) == DVZ_OK);
    AT(dvz_visual_data(mesh, "color", &color_view) == DVZ_OK && color_view.item_count == 3);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.face_id == 0);
    AT(dvz_visual_set_data(mesh, "position", positions, 6) == DVZ_OK);
    AT(dvz_scene_buffer_set_data(index, indices, sizeof(indices)) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.face_id == 1);
    // Unlit item-state decoration does not activate the material alpha used by lit fragments.
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    material.opacity = 0;
    material.base_color_factor[3] = 0;
    AT(dvz_visual_set_material(mesh, &material) == DVZ_OK);
    uint32_t item_state = DVZ_ITEM_STATE_NONE;
    AT(dvz_visual_set_data(mesh, "item_state", &item_state, 1) == DVZ_OK);
    AT(_scene_item_state_sync(scene, "initialize neutral mesh item-state style") == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.face_id == 1);
    AT(_query_test_center_pixel(runtime, figure, rendered));
    AT(rendered[0] > 200 && rendered[1] > 200 && rendered[2] > 200);
    // Adding normals selects the material-evaluating shader and must invalidate alpha uploads.
    vec3 normals[6] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1},
                       {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    AT(dvz_visual_set_data(mesh, "normal", normals, 6) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_MISS);
    AT(_query_test_center_pixel(runtime, figure, rendered));
    AT(rendered[0] == 0 && rendered[1] == 0 && rendered[2] == 0);
    material.opacity = 1;
    material.base_color_factor[3] = 1;
    AT(dvz_visual_set_material(mesh, &material) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.face_id == 1);
    AT(_query_test_center_pixel(runtime, figure, rendered));
    AT(rendered[0] > 200 && rendered[1] > 200 && rendered[2] > 200);
    AT(dvz_visual_set_visible(mesh, false) == DVZ_OK);
    request.target = DVZ_SCENE_TARGET_ITEM;
    const DvzVisualType types[2] = {DVZ_VISUAL_TYPE_POINT, DVZ_VISUAL_TYPE_PIXEL};
    const char* aliases[2] = {"diameter_px", "pixel_size_px"};
    vec3 position[1] = {{0, 0, 0}};
    DvzColor color[1] = {{255, 0, 0, 255}};
    float size[1] = {16};
    for (uint32_t i = 0; i < 2; i++)
    {
        DvzVisual* visual =
            types[i] == DVZ_VISUAL_TYPE_POINT ? dvz_point(scene, 0) : dvz_pixel(scene, 0);
        DvzVisualDataUpdate data[3] = {
            {.attr_name = "position", .data = position, .item_count = 1},
            {.attr_name = "color", .data = color, .item_count = 1},
            {.attr_name = aliases[i], .data = size, .item_count = 1},
        };
        AT(dvz_visual_set_data_many(visual, data, 3) == DVZ_OK);
        AT(_attr_index(visual, aliases[i]) == _attr_index(visual, "size"));
        AT(strcmp(visual->attrs[_attr_index(visual, "size")].name, "size") == 0);
        AT(dvz_visual_set_query_capabilities(visual, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
        AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
        AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
        AT(result.hit && result.visual_id == _scene_visual_public_id(scene, visual));
        AT(dvz_visual_set_visible(visual, false) == DVZ_OK);
    }
    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Verify composed depth ignores zero effective alpha and preserves integer identities.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_scene_query_effective_alpha(TstContext* suite, const TstCase* item)
{
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);
    DvzGpuCtxConfig config = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true,
        .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&config, &features);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&config);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    DvzDrp2RuntimeConfig runtime_config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_config);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzVisual* mesh = dvz_mesh(scene, 0);
    DvzVisual* sphere = dvz_sphere(scene, 0);
    DvzVisual* point = dvz_point(scene, 0);
    vec3 positions[6] = {
        {-.8f, -.8f, .2f}, {-.8f, .8f, .2f}, {.8f, -.8f, .2f},
        {.8f, -.8f, .2f},  {-.8f, .8f, .2f}, {.8f, .8f, .2f},
    };
    vec3 normals[6] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    DvzColor colors[6];
    for (uint32_t i = 0; i < 6; i++)
        colors[i] = dvz_color_rgba(255, 255, 255, 255);
    DvzVisualDataUpdate mesh_data[] = {
        {.attr_name = "position", .data = positions, .item_count = 6},
        {.attr_name = "normal", .data = normals, .item_count = 6},
        {.attr_name = "color", .data = colors, .item_count = 6},
    };
    AT(dvz_visual_set_data_many(mesh, mesh_data, 3) == DVZ_OK);
    vec3 point_position[1] = {{0, 0, -.4f}};
    vec3 sphere_position[1] = {{0, 0, 0}};
    DvzColor color[1] = {{255, 0, 0, 255}};
    float point_size[1] = {16}, radius[1] = {.15f};
    DvzVisualDataUpdate point_data[] = {
        {.attr_name = "position", .data = point_position, .item_count = 1},
        {.attr_name = "color", .data = color, .item_count = 1},
        {.attr_name = "size", .data = point_size, .item_count = 1},
    };
    DvzVisualDataUpdate sphere_data[] = {
        {.attr_name = "position", .data = sphere_position, .item_count = 1},
        {.attr_name = "color", .data = color, .item_count = 1},
        {.attr_name = "size", .data = radius, .item_count = 1},
    };
    AT(dvz_visual_set_data_many(point, point_data, 3) == DVZ_OK);
    AT(dvz_visual_set_data_many(sphere, sphere_data, 3) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(
           mesh, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(sphere, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, point, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, sphere, NULL) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
    DvzQueryRequest request = dvz_query_request();
    request.target = DVZ_SCENE_TARGET_ITEM;
    DvzQueryResult result = {0};
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == _scene_visual_public_id(scene, point));
    color[0].a = 0;
    AT(dvz_visual_set_data(point, "color", color, 1) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == _scene_visual_public_id(scene, sphere));
    // A zero-opacity sphere must not retain depth in the normal renderer either.
    DvzMaterialDesc material = dvz_material_desc();
    material.model = DVZ_MATERIAL_MODEL_UNLIT;
    AT(dvz_visual_set_material(sphere, &material) == DVZ_OK);
    AT(dvz_visual_set_visible(point, false) == DVZ_OK);
    uint8_t pixel[4] = {0};
    AT(_query_test_center_pixel(runtime, figure, pixel));
    AT(pixel[0] > 200 && pixel[1] < 30 && pixel[2] < 30);
    material.opacity = 0;
    AT(dvz_visual_set_material(sphere, &material) == DVZ_OK);
    AT(_query_test_center_pixel(runtime, figure, pixel));
    AT(pixel[0] > 0 && pixel[0] == pixel[1] && pixel[1] == pixel[2]);
    AT(dvz_visual_set_visible(point, true) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == _scene_visual_public_id(scene, mesh));
    material.opacity = 1;
    material.base_color_factor[3] = 0;
    AT(dvz_visual_set_material(mesh, &material) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_MISS);
    material.base_color_factor[3] = 1;
    AT(dvz_visual_set_material(mesh, &material) == DVZ_OK);
    for (uint32_t i = 0; i < 6; i++)
        colors[i].a = 0;
    AT(dvz_visual_set_data(mesh, "color", colors, 6) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_MISS);
    // A face has a flat identity while its alpha interpolates independently.
    colors[5].a = 255;
    AT(dvz_visual_set_data(mesh, "color", colors, 6) == DVZ_OK);
    request.target = DVZ_SCENE_TARGET_FACE;
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.face_id == 1);
    AT(dvz_panel_query_now_px(panel, runtime, 16, 32, &request, &result) == DVZ_OK);
    AT(!result.hit && result.status == DVZ_QUERY_STATUS_MISS);
    // Material and color changes invalidate cached single-mesh validity uploads.
    material.opacity = 0;
    AT(dvz_visual_set_material(mesh, &material) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(!result.hit);
    material.opacity = 1;
    AT(dvz_visual_set_material(mesh, &material) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 48, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.face_id == 1);
    // Scalar NaNs use the visual upload's transparent color lowering.
    DvzVisual* scalar = dvz_point(scene, 0);
    AT(dvz_visual_set_attr_format(scalar, "color", DVZ_VISUAL_ATTR_FORMAT_SCALAR_F32) == DVZ_OK);
    float value[1] = {NAN};
    point_data[1].data = value;
    AT(dvz_visual_set_data_many(scalar, point_data, 3) == DVZ_OK);
    AT(dvz_visual_set_query_capabilities(scalar, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, scalar, NULL) == DVZ_OK);
    request.target = DVZ_SCENE_TARGET_ITEM;
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(!result.hit || result.visual_id != _scene_visual_public_id(scene, scalar));
    value[0] = .5f;
    AT(dvz_visual_set_data(scalar, "color", value, 1) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(result.hit && result.visual_id == _scene_visual_public_id(scene, scalar));
    DvzPointStyleDesc style = dvz_point_style_desc();
    style.aspect = DVZ_SHAPE_ASPECT_STROKE;
    style.stroke_width_px = 2;
    AT(dvz_point_set_style(scalar, &style) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(dvz_visual_set_visible(point, false) == DVZ_OK);
    AT(dvz_visual_set_visible(sphere, false) == DVZ_OK);
    AT(dvz_visual_set_visible(mesh, false) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    style = dvz_point_style_desc();
    AT(dvz_point_set_style(scalar, &style) == DVZ_OK);
    AT(dvz_visual_set_visible(scalar, false) == DVZ_OK);
    AT(dvz_visual_set_visible(mesh, true) == DVZ_OK);
    material.model = DVZ_MATERIAL_MODEL_LIMB;
    AT(dvz_visual_set_material(mesh, &material) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(dvz_visual_set_visible(mesh, false) == DVZ_OK);
    AT(dvz_visual_set_visible(sphere, true) == DVZ_OK);
    AT(dvz_visual_set_material(sphere, &material) == DVZ_OK);
    AT(dvz_panel_query_now_px(panel, runtime, 32, 32, &request, &result) == DVZ_OK);
    AT(result.status == DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY);
    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Prove stationary hover consumes current GPU identities while preserving committed selection.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
static int test_scene_query_stationary_hover_updates(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);
    DvzGpuCtxConfig config = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true, .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&config, &features);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&config);
    if (ctx == NULL)
    {
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }
    DvzDrp2RuntimeConfig runtime_config =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_config);
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
    DvzPanel* panel = dvz_panel_full(figure);
    DvzVisual* point = dvz_point(scene, 0);
    AT(dvz_visual_set_query_capabilities(point, DVZ_QUERY_CAPABILITY_ITEM) == DVZ_OK);
    vec3 position[1] = {{0, 0, 0}};
    DvzColor color[1] = {{255, 0, 0, 255}};
    float size[1] = {12};
    DvzVisualDataUpdate updates[3] = {
        {.attr_name = "position", .data = position, .item_count = 1},
        {.attr_name = "color", .data = color, .item_count = 1},
        {.attr_name = "size", .data = size, .item_count = 1},
    };
    AT(dvz_visual_set_data_many(point, updates, 3) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, point, NULL) == DVZ_OK);
    DvzLinkChannel* channel = dvz_link_channel(scene, "stationary");
    uint64_t key[1] = {315};
    AT(dvz_visual_set_link_keys(point, channel, key, 1) == DVZ_OK);
    DvzItemInteraction* interaction = dvz_item_interaction(panel, NULL);
    DvzPointerEvent move = {.type = DVZ_POINTER_EVENT_MOVE, .pos = {32, 32}};
    AT(_scene_item_interaction_pointer(interaction, &move));
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    DvzQueryResult query = {0};
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit && query.link_key == key[0]);
    AT(interaction->hover->has_item);
    AT(dvz_selection_apply_query(interaction->selection, &query) == DVZ_OK);
    AT(dvz_selection_count(interaction->selection) == 1);
    uint64_t input_revision = figure->query_input_revision;
    for (uint32_t frame = 0; frame < 8; frame++)
    {
        _scene_notify_request_frame(figure);
        AT(dvz_figure_process_queries(figure, runtime, NULL) == 0);
        AT(scene->pending_query_count == 0);
        AT(figure->query_input_revision == input_revision);
    }

    position[0][0] = 2;
    AT(dvz_visual_set_data(point, "position", position, 1) == DVZ_OK);
    AT(scene->pending_query_count == 1);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(!query.hit && query.status == DVZ_QUERY_STATUS_MISS);
    AT(!interaction->hover->has_item);
    AT(dvz_selection_count(interaction->selection) == 1);
    position[0][0] = 0;
    AT(dvz_visual_set_data(point, "position", position, 1) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit && interaction->hover->has_item);
    key[0] = UINT64_C(0x8000000000000001);
    AT(dvz_visual_set_link_keys(point, channel, key, 1) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit && query.link_key == key[0]);
    AT(interaction->hover->item.link_key == key[0]);
    AT(dvz_selection_count(interaction->selection) == 1);

    DvzQueryRequest manual = dvz_query_request();
    manual.request_id = 37;
    manual.target = DVZ_SCENE_TARGET_ITEM;
    AT(dvz_panel_query_px(panel, 32, 32, &manual) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_visual_set_visible(point, false) == DVZ_OK);
    // A completed request from old query inputs cannot become a current hit when polled later:
    // it polls as stale, without a hit.
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.request_id == 37);
    AT(query.status == DVZ_QUERY_STATUS_STALE_DROPPED && !query.hit);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(!query.hit && !interaction->hover->has_item);
    AT(dvz_selection_count(interaction->selection) == 1);
    AT(dvz_visual_set_visible(point, true) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit && interaction->hover->has_item);

    color[0].a = 0;
    AT(dvz_visual_set_data(point, "color", color, 1) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(!query.hit && !interaction->hover->has_item);
    AT(dvz_selection_count(interaction->selection) == 1);
    color[0].a = 255;
    AT(dvz_visual_set_data(point, "color", color, 1) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(query.hit && interaction->hover->has_item);

    DvzPointerEvent press = {
        .type = DVZ_POINTER_EVENT_PRESS, .button = DVZ_POINTER_BUTTON_LEFT, .pos = {32, 32}};
    (void)_scene_item_interaction_pointer(interaction, &press);
    AT(!interaction->hover->has_item);
    position[0][0] = 2;
    AT(dvz_visual_set_data(point, "position", position, 1) == DVZ_OK);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 0);
    DvzPointerEvent drag = {
        .type = DVZ_POINTER_EVENT_DRAG, .button = DVZ_POINTER_BUTTON_LEFT, .pos = {32, 32}};
    (void)_scene_item_interaction_pointer(interaction, &drag);
    DvzPointerEvent release = {
        .type = DVZ_POINTER_EVENT_RELEASE, .button = DVZ_POINTER_BUTTON_LEFT, .pos = {32, 32}};
    (void)_scene_item_interaction_pointer(interaction, &release);
    AT(scene->pending_query_count == 0);
    release.type = DVZ_POINTER_EVENT_DRAG_STOP;
    (void)_scene_item_interaction_pointer(interaction, &release);
    AT(scene->pending_query_count == 1);
    AT(dvz_figure_process_queries(figure, runtime, NULL) == 1);
    AT(dvz_scene_poll_query(scene, &query));
    AT(!query.hit && !interaction->hover->has_item);
    AT(dvz_selection_count(interaction->selection) == 1);
    AT(scene->pending_query_count == 0);
    AT(dvz_gpu_ctx_error_count(ctx) == 0);
    dvz_scene_destroy(scene);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_scene_mesh_fragment_clip_queries(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    TST_SCENE_QUERY_REQUIRE_VKLITE(suite);
    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    AT(ctx != NULL);
    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    AT(runtime != NULL);
    DvzAlphaMode modes[] = {DVZ_ALPHA_OPAQUE, DVZ_ALPHA_BLENDED, DVZ_ALPHA_WBOIT};
    for (uint32_t lit = 0; lit < 2; lit++)
        for (uint32_t mode = 0; mode < 3; mode++)
        {
            DvzScene* scene = dvz_scene();
            DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
            DvzPanel* panel = dvz_panel_full(figure);
            DvzVisual* mesh = dvz_mesh(scene, 0);
            dvz_visual_set_query_capabilities(
                mesh, DVZ_QUERY_CAPABILITY_ITEM | DVZ_QUERY_CAPABILITY_FACE);
            vec3 pos[6] = {{-.8f, -.8f, 0}, {.8f, -.8f, 0}, {0, .8f, 0},
                           {-.8f, -.8f, 0}, {.8f, -.8f, 0}, {0, .8f, 0}};
            vec3 normals[6] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
            DvzColor colors[6];
            for (uint32_t i = 0; i < 6; i++)
                colors[i] = (DvzColor){255, 255, 255, 255};
            DvzIndex indices[6] = {0, 1, 2, 3, 4, 5};
            // Identical complete footprints lie exactly on the generic signed boundary.
            // Only the second presentation includes +0 and -0, regardless of facing.
            vec2 clip[6] = {{-0.f, 0}, {0, 0}, {0, 0}, {0, 1}, {-0.f, 1}, {0, 1}};
            AT(dvz_visual_set_data(mesh, "position", pos, 6) == DVZ_OK);
            AT(dvz_visual_set_data(mesh, "color", colors, 6) == DVZ_OK);
            if (lit)
                AT(dvz_visual_set_data(mesh, "normal", normals, 6) == DVZ_OK);
            AT(dvz_visual_set_index_data(mesh, indices, 6) == DVZ_OK);
            AT(dvz_mesh_set_fragment_clip(mesh, (const vec2*)clip, 6) == DVZ_OK);
            for (uint32_t revision = 0; revision < 3; revision++)
                AT(dvz_mesh_set_fragment_clip(mesh, (const vec2*)clip, 6) == DVZ_OK);

            DvzItemStateBufferDesc desc = dvz_item_state_buffer_desc();
            desc.slot_count = 2;
            DvzItemStateBuffer* bank = dvz_item_state_buffer(scene, &desc);
            uint32_t slots[6] = {0, 0, 0, 1, 1, 1};
            AT(dvz_visual_set_item_state_buffer(mesh, bank, slots, 6) == DVZ_OK);
            AT(dvz_visual_set_alpha_mode(mesh, modes[mode]) == DVZ_OK);
            AT(dvz_panel_add_visual(panel, mesh, NULL) == DVZ_OK);
            _dvz_scene_query_timing_enable(scene, true);
            DvzCapabilitySnapshot caps = dvz_capability_snapshot();
            caps.shader_format_glsl = true;
            for (uint32_t facing = 0; facing < 2; facing++)
            {
                if (facing)
                {
                    for (uint32_t i = 0; i < 6; i++)
                        pos[i][0] = -pos[i][0];
                    AT(dvz_visual_set_data(mesh, "position", pos, 6) == DVZ_OK);
                }
                AT(dvz_panel_query_px(
                       panel, 32, 32,
                       &(DvzQueryRequest){
                           DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 101 + facing,
                           .target = DVZ_SCENE_TARGET_FACE}) == DVZ_OK);
                AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
                DvzQueryResult result = {0};
                AT(dvz_scene_poll_query(scene, &result));
                AT(result.hit && result.face_id == 1);
            }
            uint64_t query_revision = figure->query_input_revision;
            uint64_t uploads = scene->query_executor.query_static_cache_upload_count;
            AT(scene->query_executor.query_static_cache_key_count == DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT);
            uint32_t slot = 1, word = DVZ_ITEM_STATE_HOVERED;
            AT(dvz_item_state_buffer_update(bank, &slot, &word, 1) == DVZ_OK);
            AT(figure->query_input_revision == query_revision);
            DvzItemStateVisualStyle style = dvz_item_state_visual_style();
            style.visual_flags = DVZ_ITEM_STATE_VISUAL_ALPHA;
            style.alpha = 0;
            AT(dvz_item_state_buffer_style(bank, NULL, &style, false) == DVZ_OK);
            AT(figure->query_input_revision == query_revision);
            AT(dvz_panel_query_px(
                   panel, 32, 32,
                   &(DvzQueryRequest){
                       DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 110,
                       .target = DVZ_SCENE_TARGET_FACE}) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            DvzQueryResult result = {0};
            AT(dvz_scene_poll_query(scene, &result));
            AT(result.hit && result.face_id == 1);
            // Several spatial requests and bank updates reuse the same authored profile.
            for (uint32_t repeat = 0; repeat < 3; repeat++)
            {
                word = repeat % 2 ? DVZ_ITEM_STATE_SELECTED : DVZ_ITEM_STATE_HOVERED;
                AT(dvz_item_state_buffer_update(bank, &slot, &word, 1) == DVZ_OK);
                AT(dvz_panel_query_px(panel, 30 + repeat, 32,
                       &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                           .request_id = 120 + repeat, .target = DVZ_SCENE_TARGET_FACE}) == DVZ_OK);
                AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
                AT(dvz_scene_poll_query(scene, &result));
                AT(result.hit && result.face_id == 1);
                AT(scene->query_executor.query_static_cache_key_count == DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT);
                AT(scene->query_executor.query_static_cache_upload_count == uploads);
                DvzSceneQueryTiming timing = {0};
                AT(_dvz_scene_query_timing_get(scene, &timing));
                AT(timing.static_upload_count == 0 && timing.static_upload_bytes == 0);
            }

            // Authored clip replacement and clearing invalidate retained query coverage.
            for (uint32_t i = 3; i < 6; i++)
                clip[i][1] = 0;
            AT(dvz_mesh_set_fragment_clip(mesh, (const vec2*)clip, 6) == DVZ_OK);
            AT(dvz_panel_query_px(
                   panel, 32, 32,
                   &(DvzQueryRequest){
                       DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 113,
                       .target = DVZ_SCENE_TARGET_FACE}) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            AT(dvz_scene_poll_query(scene, &result));
            AT(!result.hit);
            AT(scene->query_executor.query_static_cache_upload_count == uploads + 1);
            AT(dvz_mesh_set_fragment_clip(mesh, NULL, 0) == DVZ_OK);
            AT(dvz_panel_query_px(
                   panel, 32, 32,
                   &(DvzQueryRequest){
                       DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 114,
                       .target = DVZ_SCENE_TARGET_FACE}) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            AT(dvz_scene_poll_query(scene, &result));
            AT(result.hit);
            AT(scene->query_executor.query_static_cache_upload_count == uploads + 2);
            // Authored zero alpha remains ineligible even when decoration is hovered.
            for (uint32_t i = 0; i < 6; i++)
                colors[i].a = 0;
            AT(dvz_visual_set_data(mesh, "color", colors, 6) == DVZ_OK);
            AT(dvz_panel_query_px(
                   panel, 32, 32,
                   &(DvzQueryRequest){
                       DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest), .request_id = 112,
                       .target = DVZ_SCENE_TARGET_FACE}) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            AT(dvz_scene_poll_query(scene, &result));
            AT(!result.hit);
            for (uint32_t i = 0; i < 6; i++)
                colors[i].a = 255;
            AT(dvz_visual_set_data(mesh, "color", colors, 6) == DVZ_OK);
            AT(dvz_panel_query_px(panel, 32, 32,
                   &(DvzQueryRequest){DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest),
                       .request_id = 130, .target = DVZ_SCENE_TARGET_ITEM}) == DVZ_OK);
            AT(dvz_figure_process_queries(figure, runtime, &caps) == 1);
            AT(dvz_scene_poll_query(scene, &result));
            AT(result.hit && result.item_id == 0);
            dvz_scene_destroy(scene);
        }
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


int test_scene_query(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene";

    TST_MODULE(suite, "scene");
    TST_GROUP("query");

    TST_CASE(test_scene_query_registry_covers_active_visual_families);
    TST_CASE(test_scene_query_dense_inputs_no_phantom);
    TST_CASE(test_scene_query_rejects_untyped_render_plan);
    TST_CASE(test_scene_query_queue_processes_native_results);
    TST_CASE(test_scene_query_queue_coalesces_pending_requests);
    TST_CASE(test_scene_query_scope_lifecycle_beyond_capacity);
    TST_CASE(test_scene_query_queue_preserves_panel_local_y_orientation);
    TST_CASE(test_scene_query_deferred_guide_targets_are_unsupported);
    TST_CASE(test_scene_query_volume_sample_is_explicitly_unsupported);
    TST_CASE(test_scene_query_paint_composition_is_explicitly_unsupported);
    TST_CASE(test_scene_query_ignores_hidden_and_empty_paint);
    TST_CASE(test_scene_query_ignores_zero_effective_alpha_paint);
    TST_CASE(test_scene_query_skips_fixed_visuals);
    TST_CASE(test_scene_query_rejects_missing_query_profile);
    TST_CASE(test_scene_query_does_not_auto_select_2xr32_profile);
    TST_CASE(test_scene_query_rejects_family_unsupported_profile);
    TST_CASE(test_scene_image_query_plan_preserves_linear_color_role);
    TST_SCENE_QUERY_GPU_CASE(test_scene_image_query_resolves_sample);
    TST_SCENE_QUERY_GPU_CASE(test_scene_image_query_preserves_subpixel_texels);
    TST_SCENE_QUERY_GPU_CASE(test_scene_image_query_linear_color_sample_not_decoded);
    TST_SCENE_QUERY_GPU_CASE(test_scene_image_query_generated_rect_samples_position);
    TST_SCENE_QUERY_GPU_CASE(test_scene_image_query_panzoom_samples_transformed_position);
    TST_SCENE_QUERY_GPU_CASE(test_scene_image_query_reuses_retained_request_executor);
    TST_SCENE_QUERY_GPU_CASE(test_scene_image_sample_query_readback_failure);
    TST_SCENE_QUERY_GPU_CASE(test_scene_point_query_misses_empty_pixel);
    TST_SCENE_QUERY_GPU_CASE(test_scene_point_query_item_range_global_identity);
    TST_SCENE_QUERY_GPU_CASE(test_scene_pixel_query_accepts_square_corner);
    TST_SCENE_QUERY_GPU_CASE(test_scene_pixel_query_preserves_vertical_item_orientation);
    TST_SCENE_QUERY_GPU_CASE(test_scene_marker_query_accepts_bbox_corner);
    TST_SCENE_QUERY_GPU_CASE(test_scene_marker_query_preserves_vertical_item_orientation);
    TST_SCENE_QUERY_GPU_CASE(test_scene_sphere_query_resolves_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_sphere_query_camera_clip_surface);
    TST_SCENE_QUERY_GPU_CASE(test_scene_sphere_query_resolves_camera_arcball_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_sphere_query_preserves_camera_arcball_y_orientation);
    TST_SCENE_QUERY_GPU_CASE(test_scene_segment_query_resolves_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_segment_query_pulled_high_ids);
    TST_SCENE_QUERY_GPU_CASE(test_scene_path_query_resolves_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_path_query_round_degenerate_coverage);
    TST_SCENE_QUERY_GPU_CASE(test_scene_path_query_nonfinite_breaks);
    TST_SCENE_QUERY_GPU_CASE(test_scene_path_thin_query_segment_ids);
    TST_SCENE_QUERY_GPU_CASE(test_scene_path_query_dense_spike_tip);
    TST_SCENE_QUERY_GPU_CASE(test_scene_path_query_join_ownership);
    TST_CASE(test_scene_path_duplicate_lowering_preserves_source);
    TST_CASE(test_scene_path_nonfinite_rows_break_finite_runs);
    TST_CASE(test_scene_path_neighbour_widths_link_joints);
    TST_SCENE_QUERY_GPU_CASE(test_scene_vector_query_resolves_straight_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_vector_query_resolves_curved_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_primitive_query_resolves_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_mesh_query_resolves_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_mesh_fragment_clip_queries);
    TST_SCENE_QUERY_GPU_CASE(test_scene_query_scientific_composition);
    TST_SCENE_QUERY_GPU_CASE(test_scene_query_mesh_gpu_depth);
    TST_SCENE_QUERY_GPU_CASE(test_scene_query_mesh_depth_drives_pan);
    TST_SCENE_QUERY_GPU_CASE(test_scene_query_stationary_hover_updates);
    TST_SCENE_QUERY_GPU_CASE(test_scene_query_effective_alpha);
    TST_SCENE_QUERY_GPU_CASE(test_scene_query_optional_color_and_size_aliases);
    TST_SCENE_QUERY_GPU_CASE(test_scene_mesh_query_resolves_instance_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_image_query_resolves_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_volume_query_resolves_item);
    TST_SCENE_QUERY_GPU_CASE(test_scene_volume_query_resolves_sample);
    TST_SCENE_QUERY_GPU_CASE(test_scene_volume_query_resolves_label_sample);
    TST_SCENE_QUERY_GPU_CASE(test_scene_volume_query_resolves_high_uint_label_sample);
    TST_SCENE_QUERY_GPU_CASE(test_scene_volume_query_resolves_signed_label_sample);
    TST_SCENE_QUERY_GPU_CASE(test_scene_volume_query_resolves_sample_uvw_profile);
    TST_CASE(test_scene_volume_sample_query_rejects_deferred_policies);
    TST_CASE(test_scene_volume_sample_query_rejects_unsupported_format);
    TST_SCENE_QUERY_GPU_CASE(test_scene_volume_sample_query_readback_failure);
    TST_SCENE_QUERY_GPU_CASE(test_scene_labels_query_resolves_category);
    TST_SCENE_QUERY_GPU_CASE(test_scene_labels_query_high_unsigned_id);
    TST_CASE(test_scene_labels_query_rejects_missing_field);
    TST_CASE(test_scene_labels_query_rejects_unsupported_format);
    TST_SCENE_QUERY_GPU_CASE(test_scene_labels_query_readback_failure);
    TST_SCENE_QUERY_GPU_CASE(test_scene_query_processes_item_and_pixel_results);

    return 0;
}
