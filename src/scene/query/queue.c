/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene query queue bridge                                                                     */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "core/scene_notify_internal.h"
#include "core/pan_anchor_internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "datoviz/scene.h"
#include "interaction/internal.h"
#include "internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define DVZ_QUERY_REQUEST_KNOWN_FLAGS 0u



static bool _query_request_validate(const DvzQueryRequest* request)
{
    if (request == NULL)
        return true;
    if (!DVZ_STRUCT_VALID(request, DvzQueryRequest, DVZ_QUERY_REQUEST_KNOWN_FLAGS))
    {
        log_error("invalid DvzQueryRequest ABI prologue");
        return false;
    }
    return true;
}



DvzQueryRequest dvz_query_request(void)
{
    DvzQueryRequest request = {DVZ_STRUCT_INIT_FIELDS(DvzQueryRequest)};
    return request;
}


/**
 * Return whether two request ids belong to the same query freshness scope.
 *
 * @param lhs_request_id the first request id
 * @param rhs_request_id the second request id
 * @return true when the ids share one latest-wins scope
 */
static bool _query_request_ids_share_scope(uint64_t lhs_request_id, uint64_t rhs_request_id)
{
    if (lhs_request_id == 0 || rhs_request_id == 0)
        return lhs_request_id == 0 && rhs_request_id == 0;
    return lhs_request_id == rhs_request_id;
}



/**
 * Return whether a freshness scope still owns an outstanding request.
 *
 * A scope is live while a queued request belongs to it or a taken request holds it until its
 * result is pushed or abandoned. Navigation-depth requests never own a scope.
 *
 * @param scene the scene
 * @param scope the scope
 * @return true when the scope must keep its latest serial
 */
static bool _query_scope_live(const DvzScene* scene, const DvzRequestFreshnessScope* scope)
{
    ANN(scene);
    ANN(scope);
    if (scope->hold_count > 0)
        return true;
    for (uint32_t i = 0; i < scene->pending_query_count; i++)
    {
        const DvzPendingQueryRequest* pending = &scene->pending_queries[i];
        if (!pending->navigation_depth && pending->panel == scope->panel &&
            _query_request_ids_share_scope(pending->request.request_id, scope->request_id))
        {
            return true;
        }
    }
    return false;
}



/**
 * Free the least recently touched scope that owns no outstanding request.
 *
 * Such a scope can receive no further result, so forgetting its serial cannot let an old result
 * pass as current.
 *
 * @param scene the scene
 * @return true when a slot was freed
 */
static bool _query_scope_reclaim(DvzScene* scene)
{
    ANN(scene);
    uint32_t victim = UINT32_MAX;
    uint64_t oldest = UINT64_MAX;
    for (uint32_t i = 0; i < scene->query_scope_count; i++)
    {
        const DvzRequestFreshnessScope* scope = &scene->query_scopes[i];
        if (scope->touched_serial < oldest && !_query_scope_live(scene, scope))
        {
            victim = i;
            oldest = scope->touched_serial;
        }
    }
    if (victim == UINT32_MAX)
        return false;
    scene->query_scope_count--;
    scene->query_scopes[victim] = scene->query_scopes[scene->query_scope_count];
    scene->query_scopes[scene->query_scope_count] = (DvzRequestFreshnessScope){0};
    return true;
}



/**
 * Return the freshness scope of a request, or NULL when none is tracked.
 *
 * @param scene the scene
 * @param panel the panel
 * @param request_id the request id
 * @return the scope, or NULL
 */
static DvzRequestFreshnessScope*
_query_scope_find(DvzScene* scene, const DvzPanel* panel, uint64_t request_id)
{
    ANN(scene);
    for (uint32_t i = 0; i < scene->query_scope_count; i++)
    {
        DvzRequestFreshnessScope* scope = &scene->query_scopes[i];
        if (scope->panel == panel && _query_request_ids_share_scope(scope->request_id, request_id))
            return scope;
    }
    return NULL;
}



/**
 * Return whether a new request can be tracked in a freshness scope.
 *
 * A request reuses its existing scope. Otherwise a full table first forgets a scope that can
 * receive no further result; when every scope still owns an outstanding request, the request
 * must be rejected rather than queued without latest-wins tracking.
 *
 * @param scene the scene
 * @param panel the panel
 * @param request_id the request id
 * @return true when _query_track_request_serial() will find or create the scope
 */
static bool _query_scope_admit(DvzScene* scene, const DvzPanel* panel, uint64_t request_id)
{
    ANN(scene);
    if (_query_scope_find(scene, panel, request_id) != NULL)
        return true;
    return scene->query_scope_count < DVZ_SCENE_MAX_REQUEST_SCOPES || _query_scope_reclaim(scene);
}



/**
 * Touch one query request freshness scope admitted by _query_scope_admit().
 *
 * @param scene the scene
 * @param panel the panel
 * @param request_id the request id
 * @param freshness_serial the newest request serial
 */
static void _query_track_request_serial(
    DvzScene* scene, DvzPanel* panel, uint64_t request_id, uint64_t freshness_serial)
{
    ANN(scene);
    ANN(panel);
    DvzRequestFreshnessScope* scope = _query_scope_find(scene, panel, request_id);
    if (scope == NULL)
    {
        ASSERT(scene->query_scope_count < DVZ_SCENE_MAX_REQUEST_SCOPES);
        scope = &scene->query_scopes[scene->query_scope_count++];
        *scope = (DvzRequestFreshnessScope){.panel = panel};
    }
    scope->request_id = request_id;
    scope->freshness_serial = freshness_serial;
    scope->touched_serial = freshness_serial;
}



/**
 * Return whether a pending query is superseded by a newer request.
 *
 * @param pending the pending query
 * @param panel the panel
 * @param request_id the newer request id
 * @return true when the pending query is stale
 */
static bool _query_pending_superseded(
    const DvzPendingQueryRequest* pending, const DvzPanel* panel, uint64_t request_id)
{
    ANN(pending);
    return !pending->navigation_depth && pending->panel == panel &&
           _query_request_ids_share_scope(pending->request.request_id, request_id);
}



/**
 * Drop unresolved query requests superseded by a newer panel query.
 *
 * @param scene the scene
 * @param panel the panel
 * @param request_id the new request id
 */
static void _query_drop_superseded_requests(
    DvzScene* scene, const DvzPanel* panel, uint64_t request_id)
{
    ANN(scene);
    ANN(panel);
    uint32_t old_count = scene->pending_query_count;
    uint32_t write = 0;
    for (uint32_t read = 0; read < scene->pending_query_count; read++)
    {
        DvzPendingQueryRequest pending = scene->pending_queries[read];
        if (_query_pending_superseded(&pending, panel, request_id))
            continue;
        if (write != read)
            scene->pending_queries[write] = pending;
        write++;
    }
    for (uint32_t i = write; i < old_count; i++)
    {
        dvz_memset(
            &scene->pending_queries[i], sizeof(DvzPendingQueryRequest), 0,
            sizeof(DvzPendingQueryRequest));
    }
    scene->pending_query_count = write;
    scene->query_executor.pending_superseded_count += old_count - write;
}



/**
 * Coalesce pending query requests for one figure.
 *
 * @param scene the scene
 * @param figure the figure being processed
 */
static uint32_t _query_coalesce_pending_requests(DvzScene* scene, const DvzFigure* figure)
{
    ANN(scene);
    ANN(figure);
    bool keep[DVZ_SCENE_MAX_PENDING_REQUESTS] = {0};
    uint32_t write = 0;
    uint32_t old_count = scene->pending_query_count;

    for (int32_t i = (int32_t)scene->pending_query_count - 1; i >= 0; i--)
    {
        const DvzPendingQueryRequest* pending = &scene->pending_queries[i];
        bool keep_pending = true;
        if (pending->navigation_depth)
        {
            keep[i] = true;
            continue;
        }
        if (pending->panel != NULL && pending->panel->figure == figure)
        {
            for (uint32_t j = (uint32_t)i + 1; j < scene->pending_query_count; j++)
            {
                const DvzPendingQueryRequest* newer = &scene->pending_queries[j];
                if (!keep[j] || newer->navigation_depth)
                    continue;
                if (newer->panel != pending->panel)
                    continue;
                if (!_query_request_ids_share_scope(
                        newer->request.request_id, pending->request.request_id))
                {
                    continue;
                }
                keep_pending = false;
                break;
            }
        }
        keep[i] = keep_pending;
    }

    for (uint32_t read = 0; read < old_count; read++)
    {
        if (!keep[read])
            continue;
        if (write != read)
            scene->pending_queries[write] = scene->pending_queries[read];
        write++;
    }
    for (uint32_t i = write; i < old_count; i++)
    {
        dvz_memset(
            &scene->pending_queries[i], sizeof(DvzPendingQueryRequest), 0,
            sizeof(DvzPendingQueryRequest));
    }
    scene->pending_query_count = write;
    return old_count - write;
}



/**
 * Remove one pending query by queue index.
 *
 * @param scene the scene
 * @param index the queue index
 */
static void _query_remove_pending_at(DvzScene* scene, uint32_t index)
{
    ANN(scene);
    ASSERT(index < scene->pending_query_count);
    for (uint32_t i = index + 1; i < scene->pending_query_count; i++)
        scene->pending_queries[i - 1] = scene->pending_queries[i];
    scene->pending_query_count--;
    dvz_memset(
        &scene->pending_queries[scene->pending_query_count], sizeof(DvzPendingQueryRequest), 0,
        sizeof(DvzPendingQueryRequest));
}



/**
 * Remove one pending query for execution and hold its freshness scope until it is released.
 *
 * Use this when the result is pushed later than the removal, for example after a GPU readback.
 * The hold keeps the scope's latest serial, so a result superseded meanwhile is still dropped.
 * Navigation-depth requests take no hold.
 *
 * @param scene the scene
 * @param index the pending queue index
 * @param out the removed request
 * @return true when a scope hold was taken; release it with _scene_query_release_taken()
 */
bool _scene_query_take_pending(DvzScene* scene, uint32_t index, DvzPendingQueryRequest* out)
{
    ANN(scene);
    ANN(out);
    ASSERT(index < scene->pending_query_count);
    *out = scene->pending_queries[index];
    DvzRequestFreshnessScope* scope =
        out->navigation_depth ? NULL
                              : _query_scope_find(scene, out->panel, out->request.request_id);
    if (scope != NULL)
        scope->hold_count++;
    _query_remove_pending_at(scene, index);
    return scope != NULL;
}



/**
 * Release the scope hold of a request taken with _scene_query_take_pending().
 *
 * Call it once, after the result was pushed or the request was abandoned.
 *
 * @param scene the scene
 * @param taken the taken request
 */
void _scene_query_release_taken(DvzScene* scene, const DvzPendingQueryRequest* taken)
{
    ANN(scene);
    ANN(taken);
    if (taken->navigation_depth)
        return;
    DvzRequestFreshnessScope* scope =
        _query_scope_find(scene, taken->panel, taken->request.request_id);
    if (scope != NULL && scope->hold_count > 0)
        scope->hold_count--;
}



/**
 * Cancel pending work and invalidate outstanding request scopes before a panel slot is reused.
 *
 * @param panel panel whose lifetime is ending
 */
void _scene_query_cancel_panel(DvzPanel* panel)
{
    if (panel == NULL || panel->figure == NULL || panel->figure->scene == NULL)
        return;
    DvzScene* scene = panel->figure->scene;
    for (uint32_t i = 0; i < scene->pending_query_count;)
    {
        DvzPendingQueryRequest pending = scene->pending_queries[i];
        if (pending.panel != panel)
        {
            i++;
            continue;
        }
        _query_remove_pending_at(scene, i);
        if (pending.navigation_depth)
        {
            // End the captured binding before finishing so cancellation cannot resolve its
            // still-valid fallback plane or apply a retained drag during panel destruction.
            pending.panel = NULL;
            _scene_arcball_pan_anchor_finish(&pending, NULL);
        }
    }
    for (uint32_t i = 0; i < scene->query_scope_count; i++)
    {
        DvzRequestFreshnessScope* scope = &scene->query_scopes[i];
        if (scope->panel != panel)
            continue;
        // Keep held scopes until their caller releases them, but no old serial remains current.
        scope->freshness_serial = _scene_next_request_serial(scene);
        scope->touched_serial = scope->freshness_serial;
    }
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Queue one panel query.
 *
 * @param panel the panel
 * @param x panel-local logical x coordinate
 * @param y panel-local logical y coordinate
 * @param request query request, or NULL for defaults
 * @return 0 on success, -1 on failure
 */
DvzResult dvz_panel_query_px(DvzPanel* panel, double x, double y, const DvzQueryRequest* request)
{
    ANN(panel);
    if (!_query_request_validate(request))
        return -1;
    if (panel->figure == NULL || panel->figure->scene == NULL)
        return -1;
    DvzScene* scene = panel->figure->scene;
    DvzQueryRequest local = dvz_query_request();
    if (request != NULL)
        local = *request;

    // Reject before mutating the queues: a request without a freshness scope could later deliver
    // a superseded result as current.
    if (!_query_scope_admit(scene, panel, local.request_id))
    {
        log_error("query request rejected: every freshness scope has an outstanding request");
        return -1;
    }
    _query_drop_superseded_requests(scene, panel, local.request_id);
    _dvz_scene_query_drop_superseded_results(scene, panel, local.request_id);
    if (scene->pending_query_count >= DVZ_SCENE_MAX_PENDING_REQUESTS)
    {
        log_error("query request queue is full");
        return -1;
    }

    DvzPendingQueryRequest* pending = &scene->pending_queries[scene->pending_query_count++];
    dvz_memset(pending, sizeof(DvzPendingQueryRequest), 0, sizeof(DvzPendingQueryRequest));
    pending->panel = panel;
    pending->x = x;
    pending->y = y;
    pending->freshness_serial = _scene_next_request_serial(scene);
    pending->request = local;
    _query_track_request_serial(scene, panel, local.request_id, pending->freshness_serial);
    _scene_notify_request_frame(panel->figure);
    return 0;
}


/**
 * Queue one panel query at a DATA-coordinate point.
 *
 * @param panel the panel
 * @param x data x coordinate
 * @param y data y coordinate
 * @param request query request, or NULL for defaults
 * @return 0 on success, -1 on failure
 */
DvzResult dvz_panel_query_data(DvzPanel* panel, double x, double y, const DvzQueryRequest* request)
{
    double panel_px[2] = {0};
    if (!dvz_panel_data_to_position(
            panel, DVZ_PANEL_COORD_PANEL_PX, (const double[2]){x, y}, panel_px))
    {
        return -1;
    }
    return dvz_panel_query_px(panel, panel_px[0], panel_px[1], request);
}



/**
 * Execute queued panel queries for one figure.
 *
 * @param figure the figure
 * @param runtime the DRP2 runtime
 * @param caps the capability snapshot, or NULL for defaults
 * @return the number of consumed requests
 */
uint32_t dvz_figure_process_queries(
    DvzFigure* figure, DvzDrp2Runtime* runtime, const DvzCapabilitySnapshot* caps)
{
    ANN(figure);
    ANN(figure->scene);
    DvzScene* scene = figure->scene;
    DvzSceneRequestExecutor* executor = &scene->query_executor;
    const uint64_t superseded_count = executor->pending_superseded_count;
    executor->pending_superseded_count = 0;
    dvz_memset(
        &executor->last_timing, sizeof(DvzSceneQueryTiming), 0,
        sizeof(DvzSceneQueryTiming));
    executor->last_timing.superseded_count = superseded_count;

    DvzCapabilitySnapshot local_caps = {0};
    if (caps == NULL)
    {
        local_caps = dvz_capability_snapshot();
        caps = &local_caps;
    }
    if (!dvz_capability_snapshot_valid(caps))
        return 0;

    if (!_scene_figure_resolve_layouts(figure))
        return 0;

    // A stationary pointer gets one fresh hover query after a settled content, view or identity
    // change; this runs once per processed frame and never while a gesture owns the pointer.
    for (uint32_t i = 0; i < scene->item_interaction_count; i++)
    {
        DvzItemInteraction* interaction = &scene->item_interactions[i];
        if (interaction->active && interaction->panel != NULL &&
            interaction->panel->figure == figure)
        {
            (void)_scene_item_interaction_refresh_hover(interaction);
        }
    }

    uint32_t processed = 0;
    executor->last_timing.coalesced_count = _query_coalesce_pending_requests(scene, figure);

    for (uint32_t i = 0; i < scene->pending_query_count;)
    {
        const DvzPendingQueryRequest pending = scene->pending_queries[i];
        // Reclaim dead private requests even when processing another surviving figure.
        if (pending.navigation_depth && !_scene_arcball_pan_anchor_valid(&pending))
        {
            _query_remove_pending_at(scene, i);
            _scene_arcball_pan_anchor_finish(&pending, NULL);
            processed++;
            continue;
        }
        if (pending.panel == NULL || pending.panel->figure != figure)
        {
            i++;
            continue;
        }

        // Native queries execute synchronously, so the pre-execution snapshot is the state the
        // result describes.
        DvzSceneQueryStamp stamp = {0};
        (void)_scene_query_stamp_capture(pending.panel, &stamp);
        DvzQueryResult result = {0};
        bool completed =
            _dvz_scene_query_process_pending(figure, runtime, executor, caps, &pending, &result);
        // Remove before callbacks can append, supersede or compact the pending queue; the hold
        // keeps the request's freshness scope until its result is pushed.
        DvzPendingQueryRequest taken = {0};
        const bool held = _scene_query_take_pending(scene, i, &taken);
        if (pending.navigation_depth)
            _scene_arcball_pan_anchor_finish(&pending, completed ? &result : NULL);
        else if (completed)
        {
            (void)_scene_item_interaction_apply_query_result_stamped(
                pending.item_interaction, pending.item_interaction_kind, &result, &stamp);
            (void)_scene_query_push_result_stamped(
                scene, pending.panel, pending.freshness_serial, &stamp, &result);
        }
        if (held)
            _scene_query_release_taken(scene, &taken);
        if (completed)
        {
            executor->last_timing.completed_count++;
            if (
                result.status == DVZ_QUERY_STATUS_GPU_EXEC_FAILED ||
                result.status == DVZ_QUERY_STATUS_READBACK_FAILED ||
                result.status == DVZ_QUERY_STATUS_DECODE_FAILED)
            {
                executor->last_timing.failed_count++;
            }
        }

        processed++;
    }

    return processed;
}



/**
 * Queue and synchronously resolve one panel query.
 *
 * @param panel the panel
 * @param runtime the DRP2 runtime
 * @param x panel-local logical x coordinate
 * @param y panel-local logical y coordinate
 * @param request query request, or NULL for defaults
 * @param out_result output query result
 * @return 0 on success, -1 on failure
 */
DvzResult dvz_panel_query_now_px(
    DvzPanel* panel, DvzDrp2Runtime* runtime, double x, double y, const DvzQueryRequest* request,
    DvzQueryResult* out_result)
{
    ANN(panel);
    ANN(runtime);
    ANN(out_result);
    if (panel->figure == NULL || dvz_panel_query_px(panel, x, y, request) != 0)
        return -1;

    (void)dvz_figure_process_queries(panel->figure, runtime, NULL);
    const uint64_t request_id = request != NULL ? request->request_id : 0;
    DvzQueryResult result = {0};
    while (dvz_scene_poll_query(panel->figure->scene, &result))
    {
        if (result.request_id == request_id)
        {
            *out_result = result;
            return 0;
        }
    }
    return -1;
}
