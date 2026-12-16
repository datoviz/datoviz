/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  WASM scene bridge query packets                                                              */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "scene_api_internal.h"
#ifdef __EMSCRIPTEN__
#include <emscripten/heap.h>
#endif
#include "scene_emit/path_envelope_layout.h"



static void _query_result_init(
    const DvzFigure* figure, const DvzPendingQueryRequest* pending, DvzQueryResult* out_result)
{
    ANN(figure);
    ANN(pending);
    ANN(out_result);
    *out_result = (DvzQueryResult){0};
    out_result->request_id = pending->request.request_id;
    out_result->freshness_serial = pending->freshness_serial;
    out_result->status = DVZ_QUERY_STATUS_UNKNOWN;
    out_result->scene_id = dvz_scene_id(figure->scene);
    out_result->figure_id = dvz_figure_id(figure);
    out_result->panel_id = _scene_panel_public_id(figure, pending->panel);
    out_result->panel_position[0] = pending->x;
    out_result->panel_position[1] = pending->y;
    (void)_dvz_scene_query_framebuffer_position(
        figure, pending->panel, pending->x, pending->y, out_result->framebuffer_position);
    out_result->raw_target = pending->request.target;
    out_result->resolved_target = pending->request.target;
    out_result->value_kind = DVZ_QUERY_VALUE_NONE;
}



/**
 * Push one query result to the scene queue and keep a delivery snapshot of it.
 *
 * The snapshot is the form dvz_scene_poll_query() would return at push time. It advances only
 * when the push succeeds and the queue keeps the result; a superseded result, which the queue
 * drops, or a failed push leaves it unchanged. Later scene changes can still make the queued
 * result poll as stale.
 *
 * @param scene the WASM scene
 * @param panel the panel
 * @param freshness_serial the originating freshness serial
 * @param stamp the freshness stamp the result was computed against
 * @param result the result
 * @return true on success
 */
static bool _push_observed_query_result(
    DvzWasmApiScene* scene, DvzPanel* panel, uint64_t freshness_serial,
    const DvzSceneQueryStamp* stamp, const DvzQueryResult* result, DvzPlotFractionAxis axis)
{
    ANN(scene);
    ANN(scene->scene);
    ANN(result);
    DvzQueryResult delivered = {0};
    const bool kept = _scene_query_result_delivery(
        scene->scene, panel, freshness_serial, stamp, result, &delivered);
    if (!_scene_query_push_result_stamped(scene->scene, panel, freshness_serial, stamp, result))
        return false;
    if (kept)
    {
        scene->observed_query = delivered;
        scene->observed_query_count++;
        scene->observed_fraction_axis =
            delivered.status == DVZ_QUERY_STATUS_HIT && delivered.hit &&
                    delivered.has_visual_position && !delivered.has_data_position &&
                    isfinite(delivered.visual_position[0]) && isfinite(delivered.visual_position[1])
                ? axis
                : DVZ_PLOT_FRACTION_AXIS_NONE;
    }
    return true;
}



static bool _push_immediate_query_result(
    DvzWasmApiScene* scene, DvzPanel* panel, uint64_t freshness_serial,
    const DvzQueryResult* result)
{
    ANN(scene);
    ANN(scene->scene);
    ANN(result);
    DvzSceneQueryStamp stamp = {0};
    (void)_scene_query_stamp_capture(panel, &stamp);
    return _push_observed_query_result(scene, panel, freshness_serial, &stamp, result, DVZ_PLOT_FRACTION_AXIS_NONE);
}



/**
 * Push the result of a taken request, then release its freshness scope hold.
 *
 * @param scene the WASM scene
 * @param taken the request taken from the scene queue
 * @param held whether taking the request held its scope
 * @param result the result
 * @return true on success
 */
static bool _push_taken_query_result(
    DvzWasmApiScene* scene, const DvzPendingQueryRequest* taken, bool held,
    const DvzQueryResult* result)
{
    ANN(scene);
    ANN(taken);
    const bool pushed =
        _push_immediate_query_result(scene, taken->panel, taken->freshness_serial, result);
    if (held)
        _scene_query_release_taken(scene->scene, taken);
    return pushed;
}



// The winning slot is a panel placement, never a pointer to pass-owned scratch.
// Check the captured placement serial as well as the stamp before inverting the hit.
static DvzPlotFractionAxis _mixed_query_position(
    DvzWasmApiScene* scene, const DvzSceneQueryStamp* stamp, const DvzPanelAttach* winner,
    DvzQueryResult* result)
{
    DvzPanel* panel = scene->query_panel;
    if (winner == NULL || !stamp->valid || !result->hit || result->status != DVZ_QUERY_STATUS_HIT ||
        result->has_data_position || result->has_visual_position || panel == NULL ||
        panel != scene->query_pending.panel || panel->figure == NULL ||
        panel->figure->scene != scene->scene || result->scene_id != dvz_scene_id(scene->scene) ||
        result->figure_id != dvz_figure_id(panel->figure) ||
        result->panel_id != _scene_panel_public_id(panel->figure, panel) ||
        scene->query_input_revision != panel->figure->query_input_revision ||
        !_scene_query_stamp_current(panel, stamp))
        return DVZ_PLOT_FRACTION_AXIS_NONE;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* a = &panel->visuals[i];
        if (a != winner)
            continue;
        if (a->attach_serial == 0 || a->attach_serial != scene->query_mixed_serials[i] ||
            (a->fraction_axis != DVZ_PLOT_FRACTION_AXIS_X &&
             a->fraction_axis != DVZ_PLOT_FRACTION_AXIS_Y) ||
            a->visual == NULL || !a->visual->visible ||
            _scene_visual_public_id(scene->scene, a->visual) != result->visual_id)
            break;
        bool path = a->visual->type == DVZ_VISUAL_TYPE_PATH &&
                    result->visual_family == DVZ_SCENE_VISUAL_FAMILY_PATH;
        bool span = a->visual->type == DVZ_VISUAL_TYPE_PRIMITIVE &&
                    result->visual_family == DVZ_SCENE_VISUAL_FAMILY_PRIMITIVE;
        if (!path && !span)
            break;
        _dvz_scene_query_fill_data_position(panel->figure, &scene->query_pending, a, result);
        if (result->has_visual_position && !result->has_data_position)
            return a->fraction_axis;
        break;
    }
    return DVZ_PLOT_FRACTION_AXIS_NONE;
}


/**
 * Push the result of the active GPU query, then end it and release its freshness scope hold.
 *
 * @param scene the WASM scene
 * @param stamp the freshness stamp the query was emitted against
 * @param result the result
 * @return true on success
 */
static bool _finish_active_query(
    DvzWasmApiScene* scene, const DvzSceneQueryStamp* stamp, DvzQueryResult* result,
    const DvzPanelAttach* winner)
{
    ANN(scene);
    DvzPlotFractionAxis axis = _mixed_query_position(scene, stamp, winner, result);
    const bool pushed = _push_observed_query_result(
        scene, scene->query_panel, scene->query_pending.freshness_serial, stamp, result, axis);
    _clear_query(scene);
    return pushed;
}



static const char* _query_family_name(const DvzSceneQueryFamilyOps* ops)
{
    return ops != NULL && ops->name != NULL ? ops->name : "<none>";
}



static void _query_setup_diagnostic(
    DvzWasmApiScene* scene, const char* reason, const DvzSceneQueryFamilyOps* ops,
    DvzVisualType visual_type, uint64_t visual_id, DvzSceneTargetKind target,
    DvzQueryProfile profile)
{
    if (scene == NULL || reason == NULL)
        return;

    char diagnostic[DVZ_SCENE_DIAGNOSTIC_SIZE];
    int ret = snprintf(
        diagnostic, sizeof(diagnostic),
        "WASM query setup failed: family=%s visual_type=%u visual_id=%llu target=%u "
        "profile=%u reason=%s",
        _query_family_name(ops), (uint32_t)visual_type, (unsigned long long)visual_id,
        (uint32_t)target, (uint32_t)profile, reason);
    if (ret < 0 || (size_t)ret >= sizeof(diagnostic))
        (void)dvz_diagnostic_report_add(&scene->report, "WASM query setup failed");
    else
        (void)dvz_diagnostic_report_add(&scene->report, diagnostic);
}



static int _emit_current_query_packets(DvzWasmApiScene* scene, DvzDrp2CommandStream* stream)
{
    ANN(scene);
    ANN(stream);
    scene->frame_index++;
    scene->resource_version++;
    scene->frame_artifact =
        _scene_frame_artifact(stream, scene->resource_version, scene->frame_index);
    if (scene->frame_artifact == NULL)
    {
        (void)_fail(scene, "WASM query frame artifact creation failed");
        scene->packet_status = -2;
        return -1;
    }
    if (dvz_scene_frame_artifact_status(scene->frame_artifact) !=
        DVZ_SCENE_FRAME_ARTIFACT_STATUS_OK)
    {
        (void)_fail(scene, "WASM query DRP2 packet encoding failed");
        dvz_scene_frame_artifact_destroy(scene->frame_artifact);
        scene->frame_artifact = NULL;
        scene->packet_status = -2;
        return -1;
    }
    scene->packet_status = 0;
    return 0;
}
static void _mark_query_static_upload(DvzWasmApiScene* scene)
{
    ANN(scene);
    DvzSceneRequestExecutor* executor = &scene->scene->query_executor;
    const DvzSceneQueryPlan* plan = &scene->query_plan;
    if (!plan->mark_static_cache_uploaded || plan->static_cache_visual == NULL ||
        plan->static_cache_key_count > DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT)
    {
        return;
    }
    executor->query_static_cache_family = plan->static_cache_family;
    executor->query_static_cache_visual = plan->static_cache_visual;
    executor->query_static_cache_key_count = plan->static_cache_key_count;
    for (uint32_t i = 0; i < plan->static_cache_key_count; i++)
        executor->query_static_cache_keys[i] = plan->static_cache_keys[i];
    executor->query_static_cache_upload_count++;
}


static bool _query_emit_result_scoped(
    DvzWasmApiScene* scene, DvzFigure* figure, const DvzPendingQueryRequest* pending,
    DvzPathEnvelopeLayoutScope* layouts, bool skip_paint, DvzQueryResult* out_result)
{
    ANN(scene);
    ANN(figure);
    ANN(pending);
    ANN(out_result);
    _query_result_init(figure, pending, out_result);

    vec2 request_ndc = {0};
    if (!_scene_query_request_ndc(figure, pending->panel, pending->x, pending->y, request_ndc))
    {
        out_result->status = DVZ_QUERY_STATUS_OUTSIDE_PANEL;
        return false;
    }

    uint32_t capability = _dvz_scene_query_target_capability(pending->request.target);
    if (capability == 0)
    {
        out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_TARGET;
        return false;
    }

    out_result->profile = _dvz_scene_query_select_profile(&pending->request, &scene->caps);
    if (out_result->profile == DVZ_QUERY_PROFILE_UNSUPPORTED)
    {
        out_result->status = scene->caps.supports_readback
                                 ? DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE
                                 : DVZ_QUERY_STATUS_READBACK_FAILED;
        return false;
    }

    // Ordered paint composites over world content without depth, as in the native runtime: it
    // answers a covered request first, and only a paint miss reaches the world routes below.
    if (!skip_paint)
    {
        DvzSceneQueryPaintPass paint = {0};
        DvzSceneQueryIdentityStep paint_step = _dvz_scene_query_paint_select(
            figure, pending, out_result->profile, request_ndc, out_result, &paint);
        if (paint_step == DVZ_SCENE_QUERY_IDENTITY_READY)
        {
            paint_step = _dvz_scene_query_paint_build(
                &paint, &scene->scene->query_executor, &scene->caps, layouts, out_result);
        }
        if (paint_step == DVZ_SCENE_QUERY_IDENTITY_ANSWERED)
            return false;
        if (paint_step == DVZ_SCENE_QUERY_IDENTITY_READY)
        {
            scene->query_pending = *pending;
            scene->query_input_revision = figure->query_input_revision;
            scene->query_paint = paint;
            scene->query_painting = true;
            scene->query_plan = (DvzSceneQueryPlan){
                .target_width = paint.target_width,
                .target_height = paint.target_height,
                .format = DVZ_FORMAT_R32_UINT,
                .byte_size = sizeof(uint32_t),
            };
            scene->query_result = *out_result;
            scene->query_panel = pending->panel;
            scene->query_active = true;
            return true;
        }
    }

    // Several eligible visuals share one depth-tested identity pass, as in the native runtime.
    DvzSceneQueryIdentityPass pass = {0};
    DvzSceneQueryIdentityStep step = _dvz_scene_query_identity_select(
        figure, pending, out_result->profile, layouts, out_result, &pass);
    if (step == DVZ_SCENE_QUERY_IDENTITY_READY)
    {
        step = _dvz_scene_query_identity_build(
            &pass, &scene->scene->query_executor, &scene->caps, request_ndc, layouts,
            out_result);
    }
    if (step == DVZ_SCENE_QUERY_IDENTITY_ANSWERED)
        return false;
    if (step == DVZ_SCENE_QUERY_IDENTITY_READY)
    {
        scene->query_pending = *pending;
        scene->query_input_revision = figure->query_input_revision;
        scene->query_identity = pass;
        scene->query_composed = true;
        scene->query_plan = (DvzSceneQueryPlan){
            .target_width = pass.target_width,
            .target_height = pass.target_height,
            .format = pass.payload_format,
            .byte_size = pass.payload_size,
        };
        scene->query_result = *out_result;
        scene->query_panel = pending->panel;
        scene->query_active = true;
        return true;
    }

    // Requests the identity pass declines keep one family's plan, without cross-visual depth.
    DvzSceneTargetKind target = pending->request.target;
    if (target == DVZ_SCENE_TARGET_NONE || target == DVZ_SCENE_TARGET_OBJECT ||
        target == DVZ_SCENE_TARGET_ITEM || target == DVZ_SCENE_TARGET_FACE)
    {
        uint32_t count = 0;
        for (uint32_t i = 0; i < pending->panel->visual_count; i++)
        {
            const DvzPanelAttach* attach = &pending->panel->visuals[i];
            const DvzVisual* visual = attach->visual;
            if (visual != NULL && visual->visible && !visual->paint &&
                attach->controller_mode != DVZ_CONTROLLER_FIXED &&
                (visual->query_capabilities & capability) != 0)
                count++;
        }
        if (count > 1)
        {
            out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
            _query_setup_diagnostic(
                scene, "composed identity queries require the native runtime", NULL, 0, 0,
                target, out_result->profile);
            return false;
        }
    }

    bool attempted = false;
    uint32_t order[DVZ_SCENE_MAX_VISUALS] = {0};
    _scene_panel_visual_order(pending->panel, order);
    for (int32_t oi = (int32_t)pending->panel->visual_count - 1; oi >= 0; oi--)
    {
        const DvzPanelAttach* attach = &pending->panel->visuals[order[oi]];
        DvzVisual* visual = attach->visual;
        if (visual == NULL || !visual->visible || visual->paint)
            continue;
        if (attach->controller_mode == DVZ_CONTROLLER_FIXED)
            continue;
        if ((visual->query_capabilities & capability) == 0)
            continue;

        attempted = true;
        uint64_t visual_id = _scene_visual_public_id(figure->scene, visual);
        const DvzSceneQueryFamilyOps* ops =
            _dvz_scene_query_family_ops_for_attach(pending->panel, visual, attach, &pending->request);
        if (ops == NULL || ops->build == NULL || ops->decode == NULL)
        {
            out_result->visual_id = visual_id;
            out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
            _query_setup_diagnostic(
                scene, "missing visual-family query operations", ops, visual->type, visual_id,
                pending->request.target, out_result->profile);
            return false;
        }
        DvzSceneVisualFamily family = ops->family;

        DvzSceneQueryBuildContext build = {
            .figure = figure,
            .panel = pending->panel,
            .visual = visual,
            .attach = attach,
            .executor = &scene->scene->query_executor,
            .pending = pending,
            .caps = &scene->caps,
            .profile = out_result->profile,
            .layouts = layouts,
        };
        build.request_ndc[0] = request_ndc[0];
        build.request_ndc[1] = request_ndc[1];
        bool supports_profile = ops->supports_profile != NULL
                                    ? ops->supports_profile(&build, out_result->profile)
                                    : out_result->profile == DVZ_QUERY_PROFILE_U32_R32;
        if (!supports_profile)
        {
            out_result->visual_id = visual_id;
            out_result->visual_family = family;
            out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE;
            _query_setup_diagnostic(
                scene, "unsupported query profile for visual family", ops, visual->type, visual_id,
                pending->request.target, out_result->profile);
            return false;
        }

        // Families without a rejection hook keep this per-visual route, as in the identity pass.
        if (ops->identity_supported != NULL && ops->reject_unsupported != NULL &&
            !ops->identity_supported(visual))
        {
            out_result->visual_id = visual_id;
            out_result->visual_family = family;
            out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
            _query_setup_diagnostic(
                scene, "unsupported identity coverage or input range", ops, visual->type,
                visual_id, pending->request.target, out_result->profile);
            return false;
        }
        // Empty or emptied geometry renders nothing and answers a miss, not a build failure.
        if (_scene_query_geometry_empty(visual))
        {
            out_result->visual_id = visual_id;
            out_result->visual_family = family;
            out_result->status = DVZ_QUERY_STATUS_MISS;
            return false;
        }
        DvzSceneQueryPlan plan = {0};
        bool built = ops->build(&build, &plan);
        if (!built)
        {
            _scene_query_scratch_destroy(&plan.scratch);
            out_result->visual_id = visual_id;
            out_result->visual_family = family;
            out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
            _query_setup_diagnostic(
                scene, "visual-family query plan build failed", ops, visual->type, visual_id,
                pending->request.target, out_result->profile);
            return false;
        }
        if (!dvz_frame_plan_render_metadata_complete(plan.scratch.plan))
        {
            out_result->visual_id = visual_id;
            out_result->visual_family = family;
            out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
            _scene_query_scratch_destroy(&plan.scratch);
            _query_setup_diagnostic(
                scene, "query frame plan render metadata incomplete", ops, visual->type, visual_id,
                pending->request.target, out_result->profile);
            return false;
        }

        out_result->visual_id = visual_id;
        out_result->visual_family = family;
        scene->query_pending = *pending;
        scene->query_input_revision = figure->query_input_revision;
        scene->query_build = build;
        scene->query_build.pending = &scene->query_pending;
        // The layout scope ends with this call; asynchronous decode never resolves layouts.
        scene->query_build.layouts = NULL;
        scene->query_plan = plan;
        scene->query_result = *out_result;
        scene->query_ops = ops;
        scene->query_visual_type = visual->type;
        scene->query_family = family;
        scene->query_panel = pending->panel;
        scene->query_active = true;
        return true;
    }

    DvzVisual* visual = _dvz_scene_query_candidate_visual(pending->panel, capability);
    if (visual == NULL)
    {
        out_result->status = _dvz_scene_query_paint_capable(pending->panel, capability)
                                 ? DVZ_QUERY_STATUS_MISS
                                 : DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL;
        return false;
    }

    out_result->visual_id = _scene_visual_public_id(figure->scene, visual);
    if (attempted)
        out_result->status = DVZ_QUERY_STATUS_MISS;
    else
    {
        const DvzSceneQueryFamilyOps* fallback_ops =
            _dvz_scene_query_registry_find_visual_type(visual->type);
        DvzQueryStatus unsupported_status = DVZ_QUERY_STATUS_UNKNOWN;
        if (fallback_ops != NULL && fallback_ops->reject_unsupported != NULL &&
            fallback_ops->reject_unsupported(visual, &pending->request, &unsupported_status))
        {
            out_result->status = unsupported_status;
        }
        else
        {
            out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
        }
    }
    return false;
}



/**
 * Set up one browser query within its own layout scope.
 *
 * Each panel is planned at most once across the identity selection, its build and the
 * per-family route. The scope is released before return; the kept plan and build context hold
 * no pointer into it.
 *
 * @param scene the WASM scene
 * @param figure the figure
 * @param pending the pending request
 * @param skip_paint whether a current paint miss already answered the paint pass
 * @param out_result output result
 * @return whether GPU work was set up
 */
static bool _query_emit_result(
    DvzWasmApiScene* scene, DvzFigure* figure, const DvzPendingQueryRequest* pending,
    bool skip_paint, DvzQueryResult* out_result)
{
    DvzPathEnvelopeLayoutScope layouts;
    _scene_path_envelope_layout_scope_init(&layouts);
    bool needs_gpu =
        _query_emit_result_scoped(scene, figure, pending, &layouts, skip_paint, out_result);
    _scene_path_envelope_layout_scope_destroy(&layouts);
    return needs_gpu;
}


EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_query_pending_count(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL)
        return 0;
    return scene->scene->pending_query_count + (scene->query_deferred_active ? 1u : 0u);
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_query_active(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    return scene != NULL && scene->query_active ? 1 : 0;
}



EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_query_readback_size(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    return scene != NULL && scene->query_active ? scene->query_plan.byte_size : 0;
}



/**
 * Take the request being emitted, from the scene queue or from a deferred paint miss.
 *
 * @param owner the scene
 * @param index queue index, or UINT32_MAX for the deferred request
 * @param deferred the deferred request
 * @param deferred_held whether the deferred request holds its freshness scope
 * @param out the taken request
 * @return whether the taken request holds its freshness scope
 */
static bool _query_take(
    DvzScene* owner, uint32_t index, const DvzPendingQueryRequest* deferred, bool deferred_held,
    DvzPendingQueryRequest* out)
{
    if (index != UINT32_MAX)
        return _scene_query_take_pending(owner, index, out);
    *out = *deferred;
    return deferred_held;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_emit_query_packets(uint32_t scene_handle, uint32_t figure_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    DvzWasmApiFigure* figure = _figure(figure_handle);
    if (scene == NULL || figure == NULL || figure->owner != scene || figure->figure == NULL)
    {
        int ret = _fail(scene, "invalid WASM query packet emit request");
        if (scene != NULL)
            scene->packet_status = -1;
        return ret;
    }

    // A paint miss of this figure runs its world-only pass before newer requests.
    DvzPendingQueryRequest deferred = {0};
    DvzSceneQueryStamp deferred_stamp = {0};
    bool has_deferred = false, deferred_held = false;
    if (scene->query_deferred_active && scene->query_deferred.panel != NULL &&
        scene->query_deferred.panel->figure == figure->figure)
    {
        deferred = scene->query_deferred;
        deferred_stamp = scene->query_deferred_stamp;
        deferred_held = scene->query_deferred_held;
        has_deferred = true;
        scene->query_deferred_active = false;
        scene->query_deferred_held = false;
    }
    _clear_query(scene);
    _clear_payload(scene);
    DvzScene* owner = scene->scene;
    DvzFigure* target = figure->figure;
    if (owner == NULL)
        return _fail(scene, "invalid WASM query scene");
    if (owner->pending_query_count == 0 && !has_deferred)
        return 0;
    if (!_scene_figure_resolve_layouts(target))
    {
        if (deferred_held)
            _scene_query_release_taken(owner, &deferred);
        return _fail(scene, "WASM query layout resolution failed");
    }

    uint32_t pending_index = UINT32_MAX;
    DvzPendingQueryRequest pending = deferred;
    for (uint32_t i = 0; !has_deferred && i < owner->pending_query_count; i++)
    {
        if (owner->pending_queries[i].panel != NULL &&
            owner->pending_queries[i].panel->figure == target)
        {
            pending_index = i;
            pending = owner->pending_queries[i];
            break;
        }
    }
    if (pending_index == UINT32_MAX && !has_deferred)
        return 0;

    // The paint miss stays valid only while the scene is unchanged; otherwise paint runs again.
    const bool skip_paint =
        has_deferred && _scene_query_stamp_current(pending.panel, &deferred_stamp);
    DvzQueryResult immediate = {0};
    bool needs_gpu = _query_emit_result(scene, target, &pending, skip_paint, &immediate);
    // Snapshot the content, view and identity state this readback will describe.
    (void)_scene_query_stamp_capture(pending.panel, &scene->query_stamp);
    if (!needs_gpu)
    {
        DvzPendingQueryRequest taken = {0};
        const bool held = _query_take(owner, pending_index, &deferred, deferred_held, &taken);
        if (!_push_taken_query_result(scene, &taken, held, &immediate))
            return _fail(scene, "WASM query result queue push failed");
        return 0;
    }

    // Retain placement identities only. The stamp checks content, layout, view and DPI.
    for (uint32_t i = 0; i < pending.panel->visual_count; i++)
    {
        const DvzPanelAttach* a = &pending.panel->visuals[i];
        scene->query_mixed_serials[i] =
            a->fraction_axis != DVZ_PLOT_FRACTION_AXIS_NONE ? a->attach_serial : 0;
    }
    dvz_diagnostic_report_init(&scene->report);
    DvzCapabilitySnapshot query_caps = _wasm_capability_snapshot();
    DvzFramePlanEmitConfig emit_cfg = dvz_frame_plan_emit_config();
    emit_cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
    emit_cfg.target_width =
        scene->query_plan.target_width > 0 ? scene->query_plan.target_width : 1;
    emit_cfg.target_height =
        scene->query_plan.target_height > 0 ? scene->query_plan.target_height : 1;
    emit_cfg.color_target_format = scene->query_plan.format;

    DvzSceneRequestExecutor* executor = &owner->query_executor;
    if (executor->emitter == NULL)
    {
        if (!_ensure_query_emitter(owner))
            return _fail(scene, "WASM query emitter creation failed");
    }

    DvzFramePlan* query_frame_plan = scene->query_painting   ? scene->query_paint.plan
                                     : scene->query_composed ? scene->query_identity.plan
                                                             : scene->query_plan.scratch.plan;
    DvzDrp2CommandStream* query_stream = dvz_frame_plan_emitter_emit_drp2(
        executor->emitter, query_frame_plan, &query_caps, &scene->report, &emit_cfg);
    if (query_stream == NULL)
    {
        DvzQueryResult result = scene->query_result;
        result.status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        if (dvz_diagnostic_report_count(&scene->report) == 0)
        {
            _query_setup_diagnostic(
                scene, "DRP2 query stream snapshot emission failed", scene->query_ops,
                scene->query_visual_type, result.visual_id, pending.request.target,
                result.profile);
        }
        _clear_query(scene);
        DvzPendingQueryRequest taken = {0};
        const bool held = _query_take(owner, pending_index, &deferred, deferred_held, &taken);
        if (!_push_taken_query_result(scene, &taken, held, &result))
            return _fail(scene, "WASM query emission failure push failed");
        return 0;
    }

    if (_emit_current_query_packets(scene, query_stream) != 0)
        return -1;
    // The readback leaves the queue but keeps its freshness scope until it resolves or clears.
    scene->query_scope_held =
        _query_take(owner, pending_index, &deferred, deferred_held, &scene->query_pending);
    return 0;
}



EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_query_resolve(uint32_t scene_handle, const uint8_t* bytes, uint32_t byte_size)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL || !scene->query_active)
        return _fail(scene, "WASM query resolve requested without an active query");
    if (bytes == NULL || byte_size < scene->query_plan.byte_size)
        return _fail(scene, "WASM query readback payload is too small");

    if (scene->query_panel == NULL || scene->query_panel->figure == NULL ||
        scene->query_input_revision != scene->query_panel->figure->query_input_revision)
    {
        _clear_query(scene);
        return 0;
    }

    DvzQueryResult result = scene->query_result;
    const DvzSceneQueryStamp stamp = scene->query_stamp;
    if (!_scene_query_stamp_current(scene->query_panel, &stamp))
    {
        // The scene changed while the readback was in flight: never decode against mutated or
        // destroyed visuals, and never report the old hit as current.
        if (!_finish_active_query(scene, &stamp, &result, NULL))
            return _fail(scene, "WASM query result queue push failed");
        return 0;
    }
    if (scene->query_painting)
    {
        uint32_t token = 0;
        dvz_memcpy(&token, sizeof(token), bytes, sizeof(token));
        const DvzPanelAttach* winner = NULL;
        if (_dvz_scene_query_paint_finish(&scene->query_paint, token, &result, &winner))
        {
            if (!_finish_active_query(scene, &stamp, &result, winner))
                return _fail(scene, "WASM query result queue push failed");
            return 0;
        }
        // No paint covers the request: its world-only pass runs on the next emit.
        const DvzPendingQueryRequest pending = scene->query_pending;
        const bool held = scene->query_scope_held;
        scene->query_scope_held = false;
        _clear_query(scene);
        scene->query_deferred = pending;
        scene->query_deferred_stamp = stamp;
        scene->query_deferred_held = held;
        scene->query_deferred_active = true;
        return 0;
    }
    if (scene->query_composed)
    {
        uint32_t payload[2] = {0, 0};
        dvz_memcpy(payload, sizeof(payload), bytes, scene->query_plan.byte_size);
        const DvzPanelAttach* winner = NULL;
        _dvz_scene_query_identity_finish(
            &scene->query_identity, payload, scene->query_plan.byte_size, &result, &winner);
        if (!_finish_active_query(scene, &stamp, &result, winner))
            return _fail(scene, "WASM query result queue push failed");
        return 0;
    }
    DvzSceneQueryDecodeContext decode = {
        .build = &scene->query_build,
        .plan = &scene->query_plan,
        .bytes = bytes,
        .byte_size = scene->query_plan.byte_size,
    };
    bool decoded = false;
    if (scene->query_visual_type == DVZ_VISUAL_TYPE_POINT)
        decoded = _point_query_decode(&decode, &result);
    else if (scene->query_ops != NULL && scene->query_ops->decode != NULL)
        decoded = scene->query_ops->decode(&decode, &result);
    if (!decoded)
        result.status = DVZ_QUERY_STATUS_MISS;

    if (scene->query_ops != NULL && scene->query_ops->readout != NULL)
    {
        DvzSceneQueryReadoutContext readout = {
            .build = &scene->query_build,
            .plan = &scene->query_plan,
        };
        if (!scene->query_ops->readout(&readout, &result))
            result.status = DVZ_QUERY_STATUS_DECODE_FAILED;
    }

    _mark_query_static_upload(scene);
    if (!_finish_active_query(scene, &stamp, &result, scene->query_build.attach))
        return _fail(scene, "WASM query result queue push failed");
    return 0;
}



/*************************************************************************************************/
/*  Query result observation                                                                     */
/*************************************************************************************************/

#define DVZ_WASM_QUERY_RESULT_WORDS_VERSION 1u
#define DVZ_WASM_QUERY_RESULT_WORD_COUNT    29u



/**
 * Store a u64 as two little-endian u32 words, low word first.
 *
 * @param words output words
 * @param index index of the low word
 * @param value value to store
 */
static void _put_u64_words(uint32_t* words, uint32_t index, uint64_t value)
{
    words[index] = (uint32_t)(value & 0xFFFFFFFFu);
    words[index + 1] = (uint32_t)(value >> 32);
}



/**
 * Return how many query results the bridge has delivered to the scene queue.
 *
 * Superseded results, which the queue drops, and failed pushes are not counted.
 *
 * @param scene_handle WASM scene handle
 * @return the observed result count
 */
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_query_observed_count(uint32_t scene_handle)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    return scene != NULL ? scene->observed_query_count : 0;
}



/**
 * Copy the delivery snapshot of the last query result the bridge pushed into u32 words.
 *
 * The snapshot is the result as dvz_scene_poll_query() would have returned it at push time;
 * a scene change after the push can still make the queued result poll as stale.
 *
 * Layout (version 1): 0 version, 1 word count, 2 observation sequence, 3 status, 4 hit,
 * 5 visual family, 6 profile, 7 resolved target, 8 link channel, then little-endian u64 pairs
 * (low word first): 9 request id, 11 freshness serial, 13 scene id, 15 figure id, 17 panel id,
 * 19 visual id, 21 resolved id, 23 item id, 25 face id, 27 link key.
 *
 * @param scene_handle WASM scene handle
 * @param words output words
 * @param capacity output capacity in words
 * @return the number of words written, or 0 when no result was observed or capacity is short
 */
EMSCRIPTEN_KEEPALIVE
uint32_t
dvz_wasm_api_query_observed_words(uint32_t scene_handle, uint32_t* words, uint32_t capacity)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || words == NULL || capacity < DVZ_WASM_QUERY_RESULT_WORD_COUNT ||
        scene->observed_query_count == 0)
        return 0;
    const DvzQueryResult* r = &scene->observed_query;
    words[0] = DVZ_WASM_QUERY_RESULT_WORDS_VERSION;
    words[1] = DVZ_WASM_QUERY_RESULT_WORD_COUNT;
    words[2] = scene->observed_query_count;
    words[3] = (uint32_t)r->status;
    words[4] = r->hit ? 1u : 0u;
    words[5] = (uint32_t)r->visual_family;
    words[6] = (uint32_t)r->profile;
    words[7] = (uint32_t)r->resolved_target;
    words[8] = r->link_channel;
    _put_u64_words(words, 9, r->request_id);
    _put_u64_words(words, 11, r->freshness_serial);
    _put_u64_words(words, 13, r->scene_id);
    _put_u64_words(words, 15, r->figure_id);
    _put_u64_words(words, 17, r->panel_id);
    _put_u64_words(words, 19, r->visual_id);
    _put_u64_words(words, 21, r->resolved_id);
    _put_u64_words(words, 23, r->item_id);
    _put_u64_words(words, 25, r->face_id);
    _put_u64_words(words, 27, r->link_key);
    return DVZ_WASM_QUERY_RESULT_WORD_COUNT;
}


/**
 * Return a delivered mixed hit's native attachment coordinates, matched to a live
 * scene's most recent observation. DATA may be rebased. The caller owns a valid
 * scene handle and separate writable storage. Navigation cannot change a delivery.
 */
EMSCRIPTEN_KEEPALIVE
uint32_t dvz_wasm_api_query_observed_mixed(
    uint32_t scene_handle, uint32_t expected_sequence, uint32_t* words, uint32_t capacity)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    const uintptr_t start = (uintptr_t)words;
    const uintptr_t base = (uintptr_t)scene;
    const size_t size = 8 * sizeof(uint32_t);
    if (scene == NULL || words == NULL || capacity < 8 || expected_sequence == 0 ||
        start % _Alignof(uint32_t) != 0 || base % _Alignof(DvzWasmApiScene) != 0 ||
        start > UINTPTR_MAX - size || base > UINTPTR_MAX - sizeof(*scene) ||
        (start < base + sizeof(*scene) && base < start + size))
        return 0;
#ifdef __EMSCRIPTEN__
    const size_t heap = emscripten_get_heap_size();
    if (base + sizeof(*scene) > heap || start + size > heap)
        return 0;
#endif
    const DvzQueryResult* r = &scene->observed_query;
    const DvzPlotFractionAxis axis = scene->observed_fraction_axis;
    if (scene->scene == NULL || scene->observed_query_count != expected_sequence ||
        (axis != DVZ_PLOT_FRACTION_AXIS_X && axis != DVZ_PLOT_FRACTION_AXIS_Y) ||
        r->status != DVZ_QUERY_STATUS_HIT || !r->hit || !r->has_visual_position ||
        r->has_data_position || !isfinite(r->visual_position[0]) || !isfinite(r->visual_position[1]))
        return 0;
    uint32_t packet[8] = {1, 8, expected_sequence, (uint32_t)axis};
    for (uint32_t i = 0; i < 2; i++)
    {
        const double value = r->visual_position[i];
        uint64_t bits = 0;
        dvz_memcpy(&bits, sizeof(bits), &value, sizeof(value));
        _put_u64_words(packet, 4 + 2 * i, bits);
    }
    dvz_memcpy(words, size, packet, size);
    return 8;
}




/**
 * Return the public id of a visual the active scenario registered under a name.
 *
 * @param scene_handle WASM scene handle
 * @param name registered visual target name
 * @param out_words output id as two little-endian u32 words (low word first)
 * @return 0 on success, -1 when the scenario has no visual with that name
 */
EMSCRIPTEN_KEEPALIVE
int dvz_wasm_api_scenario_visual_id(uint32_t scene_handle, const char* name, uint32_t* out_words)
{
    DvzWasmApiScene* scene = _scene(scene_handle);
    if (scene == NULL || scene->scene == NULL || !scene->scenario_active || name == NULL ||
        out_words == NULL)
        return -1;
    const DvzScenarioContext* ctx = &scene->scenario_ctx;
    for (uint32_t i = 0; i < ctx->visual_target_count; i++)
    {
        const DvzScenarioVisualTarget* target = &ctx->visual_targets[i];
        if (target->name != NULL && target->visual != NULL && strcmp(target->name, name) == 0)
        {
            _put_u64_words(out_words, 0, _scene_visual_public_id(scene->scene, target->visual));
            return 0;
        }
    }
    return -1;
}
