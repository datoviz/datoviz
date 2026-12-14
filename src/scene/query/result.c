/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene query result helpers                                                                   */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <string.h>

#include "internal.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "datoviz/controller/panzoom.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define QUERY_STAMP_FNV_OFFSET 14695981039346656037ull
#define QUERY_STAMP_FNV_PRIME  1099511628211ull



/*************************************************************************************************/
/*  Freshness stamp helpers                                                                      */
/*************************************************************************************************/

/**
 * Mix raw bytes into a 64-bit FNV-1a fingerprint.
 *
 * @param hash current fingerprint
 * @param data bytes to mix
 * @param size byte count
 * @return updated fingerprint
 */
static uint64_t _query_stamp_mix(uint64_t hash, const void* data, size_t size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    for (size_t i = 0; i < size; i++)
    {
        hash ^= (uint64_t)bytes[i];
        hash *= QUERY_STAMP_FNV_PRIME;
    }
    return hash;
}



/**
 * Mix one unsigned integer into a fingerprint.
 *
 * @param hash current fingerprint
 * @param value value to mix
 * @return updated fingerprint
 */
static uint64_t _query_stamp_mix_u64(uint64_t hash, uint64_t value)
{
    return _query_stamp_mix(hash, &value, sizeof(value));
}



/**
 * Return whether one panel attachment can contribute to world queries.
 *
 * Generated overlays (axes, cards, legends) and fixed-controller attachments are skipped by
 * query execution, so their per-frame realization must not invalidate query results.
 *
 * @param attach panel attachment
 * @return whether the attachment is query-relevant
 */
static bool _query_stamp_attach_relevant(const DvzPanelAttach* attach)
{
    ANN(attach);
    return attach->visual != NULL && !attach->has_generated_role && !attach->infinite_line &&
           attach->controller_mode != DVZ_CONTROLLER_FIXED;
}



/**
 * Compute the query-content fingerprint of one panel.
 *
 * @param panel the panel
 * @return content fingerprint
 */
static uint64_t _query_stamp_content(const DvzPanel* panel)
{
    ANN(panel);
    ANN(panel->figure);
    ANN(panel->figure->scene);
    uint64_t hash = QUERY_STAMP_FNV_OFFSET;
    // Slot addresses can be reused; results belong to the panel's original public identity.
    hash = _query_stamp_mix_u64(hash, panel->id);
    hash = _query_stamp_mix_u64(hash, panel->figure->scene->query_content_generation);
    uint32_t count = panel->visual_count < DVZ_SCENE_MAX_VISUALS ? panel->visual_count
                                                                 : DVZ_SCENE_MAX_VISUALS;
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzPanelAttach* attach = &panel->visuals[i];
        if (!_query_stamp_attach_relevant(attach))
            continue;
        hash = _query_stamp_mix_u64(hash, (uint64_t)(uintptr_t)attach->visual);
        hash = _query_stamp_mix_u64(hash, (uint64_t)(int64_t)attach->z_layer);
        hash = _query_stamp_mix_u64(hash, (uint64_t)attach->controller_mode);
        hash = _query_stamp_mix_u64(hash, (uint64_t)attach->coord_space);
        hash = _query_stamp_mix_u64(hash, attach->insertion_index);
        hash = _scene_visual_query_fingerprint(hash, attach->visual);
    }
    return hash;
}



/**
 * Compute the view, camera and layout fingerprint of one panel.
 *
 * @param panel the panel
 * @return view fingerprint
 */
static uint64_t _query_stamp_view(const DvzPanel* panel)
{
    ANN(panel);
    ANN(panel->figure);
    uint64_t hash = QUERY_STAMP_FNV_OFFSET;
    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);
    hash = _query_stamp_mix(hash, mvp.model, sizeof(mvp.model));
    hash = _query_stamp_mix(hash, mvp.view, sizeof(mvp.view));
    hash = _query_stamp_mix(hash, mvp.proj, sizeof(mvp.proj));

    float rect[4] = {0};
    _scene_panel_pixel_rect(panel, &rect[0], &rect[1], &rect[2], &rect[3]);
    hash = _query_stamp_mix(hash, rect, sizeof(rect));

    const DvzFigure* figure = panel->figure;
    float scales[3] = {figure->device_scale_x, figure->device_scale_y, figure->render_scale};
    hash = _query_stamp_mix(hash, scales, sizeof(scales));
    hash = _query_stamp_mix_u64(hash, panel->view2d_revision);
    hash = _query_stamp_mix_u64(hash, panel->view3d_revision);
    hash = _query_stamp_mix_u64(hash, (uint64_t)panel->active_view_kind);
    return hash;
}



/*************************************************************************************************/
/*  Request scope helpers                                                                        */
/*************************************************************************************************/

/**
 * Return whether two request ids belong to the same query freshness scope.
 *
 * @param lhs_request_id the first request id
 * @param rhs_request_id the second request id
 * @return true when the ids share one latest-wins scope
 */
static bool _query_result_request_ids_share_scope(
    uint64_t lhs_request_id, uint64_t rhs_request_id)
{
    if (lhs_request_id == 0 || rhs_request_id == 0)
        return lhs_request_id == 0 && rhs_request_id == 0;
    return lhs_request_id == rhs_request_id;
}



/**
 * Return the latest query freshness serial for one request scope.
 *
 * @param scene the scene
 * @param panel the panel
 * @param request_id the request id
 * @return latest freshness serial, or zero when absent
 */
static uint64_t _query_result_latest_request_serial(
    const DvzScene* scene, const DvzPanel* panel, uint64_t request_id)
{
    ANN(scene);
    ANN(panel);
    for (uint32_t i = 0; i < scene->query_scope_count; i++)
    {
        const DvzRequestFreshnessScope* scope = &scene->query_scopes[i];
        if (scope->panel == panel &&
            _query_result_request_ids_share_scope(scope->request_id, request_id))
        {
            return scope->freshness_serial;
        }
    }
    return 0;
}



/**
 * Return whether a query result scope is still current.
 *
 * @param scene the scene
 * @param panel the panel
 * @param request_id the request id
 * @param freshness_serial the originating freshness serial
 * @return true when the result is current
 */
static bool _query_result_is_current(
    const DvzScene* scene, const DvzPanel* panel, uint64_t request_id, uint64_t freshness_serial)
{
    ANN(scene);
    ANN(panel);
    if (freshness_serial == 0)
        return true;
    uint64_t latest_serial = _query_result_latest_request_serial(scene, panel, request_id);
    return latest_serial == 0 || latest_serial == freshness_serial;
}



/**
 * Build the stale replacement of a result computed against superseded scene state.
 *
 * Request metadata is preserved; hit identity, values and keys are cleared so that a stale result
 * can never be applied or reported as a current hit.
 *
 * @param result the stale result
 * @param out output result with status DVZ_QUERY_STATUS_STALE_DROPPED
 */
static void _query_result_mark_stale(const DvzQueryResult* result, DvzQueryResult* out)
{
    ANN(result);
    ANN(out);
    DvzQueryResult stale = {0};
    stale.request_id = result->request_id;
    stale.freshness_serial = result->freshness_serial;
    stale.scene_id = result->scene_id;
    stale.figure_id = result->figure_id;
    stale.panel_id = result->panel_id;
    stale.panel_position[0] = result->panel_position[0];
    stale.panel_position[1] = result->panel_position[1];
    stale.framebuffer_position[0] = result->framebuffer_position[0];
    stale.framebuffer_position[1] = result->framebuffer_position[1];
    stale.profile = result->profile;
    stale.status = DVZ_QUERY_STATUS_STALE_DROPPED;
    stale.hit = false;
    stale.raw_target = DVZ_SCENE_TARGET_NONE;
    stale.resolved_target = DVZ_SCENE_TARGET_NONE;
    stale.value_kind = DVZ_QUERY_VALUE_NONE;
    *out = stale;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Snapshot the content, view and identity state a panel query depends on.
 *
 * @param panel the panel
 * @param out output stamp, marked invalid when the panel is detached
 * @return true when a valid stamp was captured
 */
bool _scene_query_stamp_capture(const DvzPanel* panel, DvzSceneQueryStamp* out)
{
    ANN(out);
    *out = (DvzSceneQueryStamp){0};
    if (panel == NULL || panel->figure == NULL || panel->figure->scene == NULL)
        return false;
    out->content = _query_stamp_content(panel);
    out->view = _query_stamp_view(panel);
    out->identity = panel->figure->scene->query_identity_generation;
    out->valid = true;
    return true;
}



/**
 * Return whether a captured stamp still matches the current panel state.
 *
 * A missing or invalid stamp is treated as current, which keeps unstamped synchronous callers
 * unchanged. A valid stamp is stale when its panel is detached or any generation moved.
 *
 * @param panel the panel
 * @param stamp captured stamp, or NULL
 * @return true when the stamp is current
 */
bool _scene_query_stamp_current(const DvzPanel* panel, const DvzSceneQueryStamp* stamp)
{
    if (stamp == NULL || !stamp->valid)
        return true;
    DvzSceneQueryStamp now = {0};
    if (!_scene_query_stamp_capture(panel, &now))
        return false;
    return now.content == stamp->content && now.view == stamp->view &&
           now.identity == stamp->identity;
}



/**
 * Drop queued query results superseded by a newer panel query.
 *
 * @param scene the scene
 * @param panel the panel
 * @param request_id the new request id
 */
void _dvz_scene_query_drop_superseded_results(
    DvzScene* scene, const DvzPanel* panel, uint64_t request_id)
{
    ANN(scene);
    ANN(panel);
    DvzQueuedQueryResult* kept =
        (DvzQueuedQueryResult*)dvz_calloc(DVZ_SCENE_MAX_QUERY_RESULTS, sizeof(DvzQueuedQueryResult));
    if (kept == NULL)
    {
        log_error("failed to allocate query result compaction scratch");
        return;
    }
    uint32_t kept_count = 0;
    for (uint32_t i = 0; i < scene->query_result_count; i++)
    {
        uint32_t index = (scene->query_result_head + i) % DVZ_SCENE_MAX_QUERY_RESULTS;
        DvzQueuedQueryResult queued = scene->query_results[index];
        if (queued.panel == panel &&
            _query_result_request_ids_share_scope(queued.result.request_id, request_id))
        {
            continue;
        }
        kept[kept_count++] = queued;
    }
    dvz_memset(scene->query_results, sizeof(scene->query_results), 0, sizeof(scene->query_results));
    for (uint32_t i = 0; i < kept_count; i++)
        scene->query_results[i] = kept[i];
    scene->query_result_head = 0;
    scene->query_result_count = kept_count;
    dvz_free(kept);
}



/**
 * Push one query result with the freshness stamp captured when it executed.
 *
 * @param scene the scene
 * @param panel the panel
 * @param freshness_serial the originating freshness serial
 * @param stamp execution-time freshness stamp, or NULL when the result is unstamped
 * @param result the result
 * @return true on success
 */
bool _scene_query_push_result_stamped(
    DvzScene* scene, DvzPanel* panel, uint64_t freshness_serial, const DvzSceneQueryStamp* stamp,
    const DvzQueryResult* result)
{
    ANN(scene);
    ANN(result);
    if (panel != NULL &&
        !_query_result_is_current(scene, panel, result->request_id, freshness_serial))
    {
        return true;
    }
    if (scene->query_result_count >= DVZ_SCENE_MAX_QUERY_RESULTS)
    {
        log_error("query result queue is full");
        return false;
    }
    uint32_t index =
        (scene->query_result_head + scene->query_result_count) % DVZ_SCENE_MAX_QUERY_RESULTS;
    scene->query_results[index].panel = panel;
    scene->query_results[index].query_input_revision =
        panel != NULL && panel->figure != NULL ? panel->figure->query_input_revision : 0;
    scene->query_results[index].freshness_serial = freshness_serial;
    scene->query_results[index].stamp = stamp != NULL ? *stamp : (DvzSceneQueryStamp){0};
    scene->query_results[index].result = *result;
    scene->query_result_count++;
    return true;
}



/**
 * Return the form in which a stamped result would reach dvz_scene_poll_query() if pushed now.
 *
 * This lets host bridges observe the delivered result without consuming the scene queue.
 *
 * @param scene the scene
 * @param panel the panel, or NULL for an unscoped result
 * @param freshness_serial the originating freshness serial
 * @param stamp execution-time freshness stamp, or NULL when the result is unstamped
 * @param result the result
 * @param out the delivered result: unchanged, or its stale replacement when the stamp moved
 * @return false when a newer request in the same scope supersedes the result, which a push drops
 */
bool _scene_query_result_delivery(
    const DvzScene* scene, const DvzPanel* panel, uint64_t freshness_serial,
    const DvzSceneQueryStamp* stamp, const DvzQueryResult* result, DvzQueryResult* out)
{
    ANN(scene);
    ANN(result);
    ANN(out);
    if (panel != NULL &&
        !_query_result_is_current(scene, panel, result->request_id, freshness_serial))
    {
        return false;
    }
    bool stale =
        panel != NULL && (panel->figure == NULL || !_scene_query_stamp_current(panel, stamp));
    if (stale)
        _query_result_mark_stale(result, out);
    else
        *out = *result;
    return true;
}



/**
 * Push one native query result computed against the current scene state.
 *
 * @param scene the scene
 * @param panel the panel
 * @param freshness_serial the originating freshness serial
 * @param result the result
 * @return true on success
 */
bool _dvz_scene_query_push_result(
    DvzScene* scene, DvzPanel* panel, uint64_t freshness_serial, const DvzQueryResult* result)
{
    DvzSceneQueryStamp stamp = {0};
    (void)_scene_query_stamp_capture(panel, &stamp);
    return _scene_query_push_result_stamped(scene, panel, freshness_serial, &stamp, result);
}



/**
 * Decode a standard r32uint target-id query payload.
 *
 * @param ctx decode context
 * @param family resolved visual family
 * @param target resolved query target
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
bool _dvz_scene_query_decode_target_id(
    const DvzSceneQueryDecodeContext* ctx, DvzSceneVisualFamily family,
    DvzSceneTargetKind target, DvzQueryResult* out_result)
{
    ANN(ctx);
    ANN(ctx->build);
    ANN(ctx->build->figure);
    ANN(ctx->build->visual);
    ANN(ctx->bytes);
    ANN(out_result);
    if (ctx->byte_size < sizeof(uint32_t))
    {
        out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
        return true;
    }

    uint32_t encoded = 0;
    dvz_memcpy(&encoded, sizeof(encoded), ctx->bytes, sizeof(encoded));
    if (encoded == 0)
        return false;

    uint64_t target_id = (uint64_t)encoded - 1u;
    DvzVisual* visual = ctx->build->visual;
    out_result->status = DVZ_QUERY_STATUS_HIT;
    out_result->hit = true;
    out_result->visual_id = _scene_visual_public_id(ctx->build->figure->scene, visual);
    out_result->visual_family = family;
    out_result->payload_version = 1;
    out_result->raw_target = target;
    out_result->raw_id = target_id;
    out_result->resolved_target = target;
    out_result->resolved_id = target_id;
    if (target == DVZ_SCENE_TARGET_ITEM)
    {
        out_result->item_id = target_id;
        if (visual->link_keys != NULL && target_id < visual->link_key_count)
        {
            out_result->link_key = visual->link_keys[target_id];
            out_result->link_channel = dvz_link_channel_id(visual->link_channel);
        }
    }
    else if (target == DVZ_SCENE_TARGET_FACE)
    {
        out_result->face_id = target_id;
        out_result->primitive_id = target_id;
        if (visual->face_link_keys != NULL && target_id < visual->face_link_key_count)
        {
            out_result->link_key = visual->face_link_keys[target_id];
            out_result->link_channel = dvz_link_channel_id(visual->face_link_channel);
        }
    }
    return true;
}



/**
 * Decode a standard r32uint item-id query payload.
 *
 * @param ctx decode context
 * @param family resolved visual family
 * @param out_result output query result
 * @return true when a terminal result was produced
 */
bool _dvz_scene_query_decode_item_id(
    const DvzSceneQueryDecodeContext* ctx, DvzSceneVisualFamily family,
    DvzQueryResult* out_result)
{
    return _dvz_scene_query_decode_target_id(
        ctx, family, DVZ_SCENE_TARGET_ITEM, out_result);
}



/**
 * Poll one resolved query result.
 *
 * @param scene the scene
 * @param out_result output query result
 * @return true when a result was written
 */
bool dvz_scene_poll_query(DvzScene* scene, DvzQueryResult* out_result)
{
    ANN(scene);
    ANN(out_result);

    while (scene->query_result_count > 0)
    {
        uint32_t index = scene->query_result_head;
        const DvzQueuedQueryResult* queued = &scene->query_results[index];
        // Results describe the state captured before execution; a moved query-input revision or
        // stamp means the scene changed since, so the result polls as stale without a hit.
        bool stale = queued->panel != NULL &&
                     (queued->panel->figure == NULL ||
                      queued->query_input_revision != queued->panel->figure->query_input_revision ||
                      !_scene_query_stamp_current(queued->panel, &queued->stamp));
        if (stale)
            _query_result_mark_stale(&queued->result, out_result);
        else
            *out_result = queued->result;
        dvz_memset(
            &scene->query_results[index], sizeof(DvzQueuedQueryResult), 0,
            sizeof(DvzQueuedQueryResult));
        scene->query_result_head = (index + 1) % DVZ_SCENE_MAX_QUERY_RESULTS;
        scene->query_result_count--;
        return true;
    }

    return false;
}
