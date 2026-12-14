/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene query execution                                                                        */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "_assertions.h"
#include "_log.h"
#include "_time_utils.h"
#include "internal.h"
#include "_visual_internal.h"
#include "core/coord_transform_internal.h"
#include "scene_emit/panel_render_plan.h"
#include "scene_emit/path_envelope_layout.h"
#include "scene_emit/visual_lowering.h"
#include "registry/registry.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether paint has any contribution that is not provably transparent.
 *
 * @param visual visible drawable paint visual
 * @return whether its spans and effective material alpha permit coverage
 */
static bool _query_paint_contributes(const DvzVisual* visual)
{
    ANN(visual);
    if (visual->draw_span_count > 0)
    {
        bool has_span = false;
        for (uint32_t i = 0; i < visual->draw_span_count; i++)
            has_span = has_span || visual->draw_spans[i].index_count > 0;
        if (!has_span)
            return false;
    }
    return _dvz_scene_query_material_contributes(visual);
}



/**
 * Mark retained static uploads after a successful command execution.
 *
 * @param executor retained query executor
 * @param plan query plan carrying static cache versions
 */
static void _query_mark_static_upload(
    DvzSceneRequestExecutor* executor, const DvzSceneQueryPlan* plan)
{
    ANN(executor);
    ANN(plan);
    _Static_assert(sizeof(executor->query_static_cache_keys) == sizeof(plan->static_cache_keys),
                   "query cache producer and executor key capacities must agree");
    if (
        !plan->mark_static_cache_uploaded || plan->static_cache_visual == NULL ||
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



/**
 * Initialize a query result from one pending request.
 *
 * @param figure the figure
 * @param pending the pending query
 * @param out_result output result
 */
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
 * Reset retained query resources when the next plan uses a different resource schema.
 *
 * @param executor retained query executor
 * @param family query visual family
 * @param target query target
 * @param profile selected payload profile
 */
static void _query_executor_reset_for_schema(
    DvzSceneRequestExecutor* executor, DvzSceneVisualFamily family, DvzSceneTargetKind target,
    DvzQueryProfile profile)
{
    ANN(executor);
    if (
        executor->active_query_composed ||
        (executor->active_query_family != DVZ_SCENE_VISUAL_FAMILY_NONE &&
        (executor->active_query_family != family || executor->active_query_target != target ||
         executor->active_query_profile != profile)))
    {
        _scene_request_executor_destroy(executor);
    }
}



/**
 * Return whether an attachment draws with the polar clip.
 *
 * @param panel the panel
 * @param attach the attachment
 * @return whether its DATA draws discard outside the polar drawn sector
 */
static bool _query_attach_polar_clipped(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    DvzPolarClip clip = {0};
    return _panel_polar_clip(panel, attach, &clip);
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve one native query request within its request scope.
 *
 * @param figure the figure
 * @param runtime the DRP2 runtime
 * @param executor retained request executor
 * @param caps capability snapshot
 * @param pending pending query request
 * @param layouts request-scoped panel layouts
 * @param out_result output result
 * @param out_attach output attachment that answered the request, NULL when none did
 * @return true when a result was produced
 */
static bool _query_process_pending_scoped(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const DvzPendingQueryRequest* pending,
    DvzPathEnvelopeLayoutScope* layouts, DvzQueryResult* out_result,
    const DvzPanelAttach** out_attach)
{
    ANN(figure);
    ANN(executor);
    ANN(caps);
    ANN(pending);
    ANN(out_result);
    ANN(out_attach);
    *out_attach = NULL;
    _query_result_init(figure, pending, out_result);

    vec2 request_ndc = {0};
    if (!_scene_query_request_ndc(figure, pending->panel, pending->x, pending->y, request_ndc))
    {
        out_result->status = DVZ_QUERY_STATUS_OUTSIDE_PANEL;
        return true;
    }

    // Polar clip (ARCH-POLAR-1): outside the drawn sector of a POLAR panel, the clipped DATA
    // draws cover nothing, exactly like the fragment test of their polar variant.
    bool polar_outside = false;
    DvzPolarFrame polar_frame = {0};
    if (_panel_polar_frame(pending->panel, &polar_frame))
    {
        const double fpx[2] = {
            (double)pending->panel->desc.x * (double)figure->width + pending->x,
            (double)pending->panel->desc.y * (double)figure->height + pending->y};
        polar_outside = !_polar_frame_contains_px(&polar_frame, fpx);
    }

    uint32_t capability = _dvz_scene_query_target_capability(pending->request.target);
    if (capability == 0)
    {
        out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_TARGET;
        return true;
    }

    out_result->profile = _dvz_scene_query_select_profile(&pending->request, caps);
    if (out_result->profile == DVZ_QUERY_PROFILE_UNSUPPORTED)
    {
        out_result->status = caps->supports_readback ? DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE
                                                     : DVZ_QUERY_STATUS_READBACK_FAILED;
        return true;
    }

    /* Ordered paint is composited after world geometry, independently of ordinary
     * visual attachment order and query capability bits. The current per-visual
     * identity passes cannot reproduce its item/role composition or semantic
     * identity. Conservatively reject the panel query until a combined GPU
     * composition path exists; never return a background hit or triangle ID.
     * Empty/hidden/zero-effective-alpha paint contributes no coverage and does not
     * block querying. All paint is excluded from the ordinary family paths below. */
    for (uint32_t i = 0; i < pending->panel->visual_count; i++)
    {
        DvzVisual* visual = pending->panel->visuals[i].visual;
        if (visual == NULL || !visual->paint ||
            !_scene_panel_render_visual_is_visible_drawable(visual) ||
            !_query_paint_contributes(visual))
        {
            continue;
        }
        out_result->visual_id = _scene_visual_public_id(figure->scene, visual);
        out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
        return true;
    }

    /* Several world visuals answering an item or face target, or a navigation-depth request,
     * are arbitrated on GPU depth by one request-centred identity pass, with foreground
     * nonselectable content as blockers. */
    if (!polar_outside &&
        _dvz_scene_query_identity_process(
            figure, runtime, executor, caps, pending, request_ndc, out_result->profile, layouts,
            out_result, out_attach))
    {
        out_result->freshness_serial = pending->freshness_serial;
        return true;
    }

    /* The identity pass declined the request, for instance because an eligible visual has no
     * shared identity contribution. Per-visual FACE results carry no comparable depth, so
     * returning the first hit would depend on attachment order; fail closed instead. */
    if (pending->request.target == DVZ_SCENE_TARGET_FACE ||
        pending->request.target == DVZ_SCENE_TARGET_TRIANGLE)
    {
        uint32_t eligible_count = 0;
        uint32_t face_order[DVZ_SCENE_MAX_VISUALS] = {0};
        _scene_panel_visual_order(pending->panel, face_order);
        for (uint32_t oi = 0; oi < pending->panel->visual_count; oi++)
        {
            const DvzPanelAttach* attach = &pending->panel->visuals[face_order[oi]];
            DvzVisual* visual = attach->visual;
            if (visual == NULL || !visual->visible || visual->paint ||
                attach->controller_mode == DVZ_CONTROLLER_FIXED ||
                (visual->query_capabilities & capability) == 0 ||
                !_dvz_scene_query_material_contributes(visual) ||
                (polar_outside && _query_attach_polar_clipped(pending->panel, attach)))
                continue;
            const DvzSceneQueryFamilyOps* ops = _dvz_scene_query_family_ops_for_attach(
                pending->panel, visual, attach, &pending->request);
            if (ops != NULL && ops->build != NULL && ops->decode != NULL)
                eligible_count++;
        }
        if (eligible_count > 1)
        {
            out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
            return true;
        }
    }

    bool native_attempted = false;
    DvzVisual* navigation_visual = NULL;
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
        if (polar_outside && _query_attach_polar_clipped(pending->panel, attach))
            continue;
        if (!pending->navigation_depth && (visual->query_capabilities & capability) == 0)
            continue;
        /* Zero effective material alpha renders nothing and answers a miss (D03). */
        if (!_dvz_scene_query_material_contributes(visual))
        {
            native_attempted = true;
            continue;
        }
        const DvzSceneQueryFamilyOps* ops = pending->navigation_depth
            ? _dvz_scene_query_family_ops_for_navigation_depth(
                  pending->panel, visual, &pending->request)
            : _dvz_scene_query_family_ops_for_attach(
                  pending->panel, visual, attach, &pending->request);
        if (ops == NULL || ops->build == NULL || ops->decode == NULL)
            continue;
        if (navigation_visual == NULL)
            navigation_visual = visual;
        native_attempted = true;
        if (_dvz_scene_query_execute_family(
                figure, runtime, executor, caps, pending, request_ndc, out_result->profile,
                visual, attach, ops, layouts, out_result))
        {
            *out_attach = attach;
            out_result->freshness_serial = pending->freshness_serial;
            out_result->profile = _dvz_scene_query_select_profile(&pending->request, caps);
            return true;
        }
    }

    DvzVisual* visual = pending->navigation_depth
        ? navigation_visual : _dvz_scene_query_candidate_visual(pending->panel, capability);
    if (visual == NULL)
    {
        out_result->status = DVZ_QUERY_STATUS_NO_CAPABLE_VISUAL;
        return true;
    }

    if (native_attempted)
    {
        out_result->visual_id = _scene_visual_public_id(figure->scene, visual);
        out_result->status = DVZ_QUERY_STATUS_MISS;
        return true;
    }

    const DvzSceneQueryFamilyOps* fallback_ops =
        _dvz_scene_query_registry_find_visual_type(visual->type);
    DvzQueryStatus unsupported_status = DVZ_QUERY_STATUS_UNKNOWN;
    if (
        fallback_ops != NULL && fallback_ops->reject_unsupported != NULL &&
        fallback_ops->reject_unsupported(visual, &pending->request, &unsupported_status))
    {
        out_result->visual_id = _scene_visual_public_id(figure->scene, visual);
        out_result->status = unsupported_status;
        return true;
    }

    out_result->visual_id = _scene_visual_public_id(figure->scene, visual);
    out_result->status = runtime == NULL ? DVZ_QUERY_STATUS_GPU_EXEC_FAILED
                                         : DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY;
    return true;
}



/**
 * Return whether a panel is planar (2D) for the Q1 inverse.
 *
 * @param panel the panel
 * @return false for 3D views and camera-driven panels
 */
static bool _query_panel_planar(const DvzPanel* panel)
{
    return panel->active_view_kind != DVZ_PANEL_VIEW_KIND_3D && panel->camera == NULL &&
           panel->arcball == NULL && panel->turntable == NULL && panel->fly == NULL;
}



/**
 * Fill the Q1 DATA position of a hit: the inverse of the query pixel through the hit attachment's
 * drawn geometry (resolved viewport, navigation, affine model) and its bound-domain scales.
 *
 * The attachment is the one whose draw answered the request (the identity slot or family route
 * that hit), not the first attachment of the hit visual: a visual attached twice with different
 * coordinate spaces or viewports inverts through the placement that was hit.
 *
 * Only a HIT on a DATA attachment (not FIXED) of a planar panel with a non-empty viewport and a
 * finite inverse sets `has_data_position`; every other result leaves it false. Item ids are never
 * changed.
 *
 * @param figure the figure
 * @param pending the pending query
 * @param attach the attachment that answered the request, or NULL
 * @param result the result to complete
 */
void _dvz_scene_query_fill_data_position(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, const DvzPanelAttach* attach,
    DvzQueryResult* result)
{
    ANN(figure);
    ANN(pending);
    ANN(result);
    result->has_data_position = false;
    result->data_position[0] = 0.0;
    result->data_position[1] = 0.0;
    result->data_position[2] = 0.0;
    DvzPanel* panel = pending->panel;
    if (!result->hit || result->status != DVZ_QUERY_STATUS_HIT || panel == NULL ||
        figure->scene == NULL || !_query_panel_planar(panel))
        return;
    // An unrouted hit cannot name its placement: fail closed rather than guess.
    if (attach == NULL || attach->visual == NULL ||
        _scene_visual_public_id(figure->scene, attach->visual) != result->visual_id)
        return;
    if (attach->coord_space != DVZ_VISUAL_COORD_DATA ||
        attach->controller_mode == DVZ_CONTROLLER_FIXED)
        return;
    // Invert through the rectangle the attachment was drawn into: its PLOT, PANEL or TARGET
    // viewport, snapped like draw emission (N1), not always the plot rectangle.
    double viewport[4] = {0};
    if (!_scene_query_attach_drawn_viewport(panel, attach->visual, attach, viewport))
        return;
    const double figure_px[2] = {
        (double)panel->desc.x * (double)figure->width + result->panel_position[0],
        (double)panel->desc.y * (double)figure->height + result->panel_position[1]};
    double data[2] = {0};
    if (!_scene_panel_attach_viewport_to_data(panel, attach, viewport, figure_px, data))
        return;
    if (attach->fraction_axis != DVZ_PLOT_FRACTION_AXIS_NONE)
    {
        result->visual_position[0] = data[0];
        result->visual_position[1] = data[1];
        result->visual_position[2] = 0.0;
        result->has_visual_position = true;
        return;
    }
    result->data_position[0] = data[0];
    result->data_position[1] = data[1];
    result->has_data_position = true;
}



/**
 * Resolve one native query request through visual-family query operations.
 *
 * The request owns one layout scope: each panel is planned at most once across the identity
 * pass and the per-family route, and the scope is released before this function returns.
 *
 * @param figure the figure
 * @param runtime the DRP2 runtime
 * @param executor retained request executor
 * @param caps capability snapshot
 * @param pending pending query request
 * @param out_result output result
 * @return true when a result was produced
 */
bool _dvz_scene_query_process_pending(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps,
    const DvzPendingQueryRequest* pending, DvzQueryResult* out_result)
{
    DvzPathEnvelopeLayoutScope layouts;
    _scene_path_envelope_layout_scope_init(&layouts);
    const DvzPanelAttach* attach = NULL;
    bool done = _query_process_pending_scoped(
        figure, runtime, executor, caps, pending, &layouts, out_result, &attach);
    _scene_path_envelope_layout_scope_destroy(&layouts);
    if (done)
        _dvz_scene_query_fill_data_position(figure, pending, attach, out_result);
    return done;
}



/**
 * Execute one native query with a visual-family operation table.
 *
 * @param figure the figure
 * @param runtime the caller runtime
 * @param executor retained query executor
 * @param caps capability snapshot
 * @param pending pending query request
 * @param request_ndc panel-local NDC coordinate
 * @param profile selected query profile
 * @param visual candidate visual
 * @param attach the candidate's queried attachment, or NULL for its first
 * @param ops family operation table
 * @param layouts request-scoped panel layouts, may be NULL
 * @param out_result output result
 * @return true when the family produced a terminal result
 */
bool _dvz_scene_query_execute_family(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const DvzPendingQueryRequest* pending,
    const vec2 request_ndc, DvzQueryProfile profile, DvzVisual* visual,
    const DvzPanelAttach* attach, const DvzSceneQueryFamilyOps* ops,
    DvzPathEnvelopeLayoutScope* layouts, DvzQueryResult* out_result)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(executor);
    ANN(caps);
    ANN(pending);
    ANN(request_ndc);
    ANN(visual);
    ANN(ops);
    ANN(out_result);
    out_result->visual_id = _scene_visual_public_id(figure->scene, visual);
    out_result->visual_family = ops->family;
    if (ops->build == NULL || ops->decode == NULL)
        return false;

    DvzSceneQueryBuildContext build = {
        .figure = figure,
        .panel = pending->panel,
        .visual = visual,
        .attach = attach,
        .executor = executor,
        .pending = pending,
        .caps = caps,
        .profile = profile,
        .layouts = layouts,
    };
    build.request_ndc[0] = request_ndc[0];
    build.request_ndc[1] = request_ndc[1];
    bool supports_profile = ops->supports_profile != NULL
                                ? ops->supports_profile(&build, profile)
                                : profile == DVZ_QUERY_PROFILE_U32_R32;
    if (!supports_profile)
    {
        out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE;
        return true;
    }
    if (runtime == NULL)
    {
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return true;
    }
    _query_executor_reset_for_schema(executor, ops->family, pending->request.target, profile);
    if (!_scene_request_executor_prepare(executor, runtime))
    {
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return true;
    }
    executor->active_query_family = ops->family;
    executor->active_query_target = pending->request.target;
    executor->active_query_profile = profile;

    DvzSceneQueryPlan plan = {0};
    uint64_t phase_start = executor->timing_enabled ? dvz_time_monotonic_ns() : 0;
    if (!ops->build(&build, &plan))
    {
        _scene_query_scratch_destroy(&plan.scratch);
        if (plan.failure_status != DVZ_QUERY_STATUS_UNKNOWN)
        {
            out_result->hit = false;
            out_result->status = plan.failure_status;
            return true;
        }
        return false;
    }
    if (executor->timing_enabled)
        executor->last_timing.build_ns += dvz_time_monotonic_ns() - phase_start;
    if (plan.derived_vertex_count > executor->last_timing.derived_vertex_count)
        executor->last_timing.derived_vertex_count = plan.derived_vertex_count;
    executor->last_timing.static_upload_bytes += plan.static_upload_bytes;
    executor->last_timing.retained_resource_bytes = plan.retained_resource_bytes;
    if (!dvz_frame_plan_render_metadata_complete(plan.scratch.plan))
    {
        log_error("query render plan missing typed visual metadata");
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _scene_query_scratch_destroy(&plan.scratch);
        return true;
    }

    uint8_t bytes[DVZ_SCENE_QUERY_PAYLOAD_WORDS * sizeof(uint32_t)] = {0};
    bool executed = false;
    bool ok = false;
    if (ops->execute != NULL)
    {
        ok = ops->execute(&build, executor, caps, &plan, bytes, plan.byte_size, &executed);
    }
    else
    {
        ok = _dvz_scene_query_execute_readback(
            figure->scene, executor, caps, plan.scratch.plan, plan.target_width,
            plan.target_height, plan.format, bytes, plan.byte_size, &executed);
    }
    if (executed)
    {
        _query_mark_static_upload(executor, &plan);
        if (plan.mark_static_cache_uploaded)
            executor->last_timing.static_upload_count++;
    }
    if (!ok)
    {
        out_result->status =
            executed ? DVZ_QUERY_STATUS_READBACK_FAILED : DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _scene_query_scratch_destroy(&plan.scratch);
        return true;
    }

    DvzSceneQueryDecodeContext decode = {
        .build = &build,
        .plan = &plan,
        .bytes = bytes,
        .byte_size = plan.byte_size,
    };
    phase_start = executor->timing_enabled ? dvz_time_monotonic_ns() : 0;
    if (!ops->decode(&decode, out_result))
    {
        _scene_query_scratch_destroy(&plan.scratch);
        return false;
    }
    if (executor->timing_enabled)
        executor->last_timing.decode_ns += dvz_time_monotonic_ns() - phase_start;

    if (ops->readout != NULL)
    {
        DvzSceneQueryReadoutContext readout = {
            .build = &build,
            .plan = &plan,
        };
        phase_start = executor->timing_enabled ? dvz_time_monotonic_ns() : 0;
        if (!ops->readout(&readout, out_result))
            out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
        if (executor->timing_enabled)
            executor->last_timing.readout_ns += dvz_time_monotonic_ns() - phase_start;
    }

    _scene_query_scratch_destroy(&plan.scratch);
    return true;
}
