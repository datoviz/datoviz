/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene query identity pass                                                                    */
/*************************************************************************************************/

/* One request-centred identity pass arbitrates item and face queries across several world
 * visuals on GPU depth. Every participating visual draws its family query contribution into one
 * render node sharing one r32uint target and one depth buffer. Each selectable visual owns a
 * compact token range frozen for the request; visible depth-writing visuals that cannot answer
 * the target draw one reserved blocker token. The CPU only maps the read-back token to a visual
 * and local identity, then reuses the family decode and readout.
 *
 * Face requests with the U64_RG32 profile read an identity/depth pair whose second word is the
 * winning fragment depth. Private navigation-depth requests collect the visuals that supply GPU
 * pan depth as ordinary participants, without blockers, and return their private result. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include "_scene.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_time_utils.h"
#include "internal.h"
#include "scene_emit/visual_lowering.h"
#include "registry/registry.h"



/*************************************************************************************************/
/*  Typedefs                                                                                     */
/*************************************************************************************************/

struct DvzQueryIdentitySlot
{
    DvzVisual* visual;
    const DvzPanelAttach* attach; /* the contributing attachment of `visual` */
    const DvzSceneQueryFamilyOps* ops;
    bool blocker;
    DvzQueryStatus blocker_status; /* reported when the blocker wins; UNSUPPORTED_TARGET if 0 */
    /* The family builds its geometry already mapped from the drawn viewport into the panel
     * query frame (path envelopes), so the attachment frame must not be applied again. */
    bool query_frame_geometry;
    DvzSceneTargetKind target;
    bool contributed;
    uint32_t node_slot;
    DvzPendingQueryRequest pending;
    DvzSceneQueryBuildContext build;
    DvzSceneQueryPlan plan;
    DvzSceneQueryIdentity identity;
    DvzFramePlanVisualMeta metadata;
};



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether an identity pass can answer one request target.
 *
 * @param target requested target
 * @return true for object, item and face targets
 */
static bool _identity_target_supported(DvzSceneTargetKind target)
{
    return target == DVZ_SCENE_TARGET_NONE || target == DVZ_SCENE_TARGET_OBJECT ||
           target == DVZ_SCENE_TARGET_ITEM || target == DVZ_SCENE_TARGET_FACE ||
           target == DVZ_SCENE_TARGET_TRIANGLE;
}



/**
 * Return whether a family can contribute one visual to an identity pass.
 *
 * @param ops family query operations
 * @param visual retained visual
 * @return true when the family builder supports shared identity contributions
 */
static bool _identity_family_supported(const DvzSceneQueryFamilyOps* ops, const DvzVisual* visual)
{
    return ops != NULL && ops->build != NULL && ops->decode != NULL &&
           ops->identity_supported != NULL && ops->identity_supported(visual);
}



/**
 * Return whether a visual writes depth as an opaque or alpha-masked surface.
 *
 * @param visual retained visual
 * @return true when the visual occludes deeper content in the rendered frame
 */
static bool _identity_visual_occludes(const DvzVisual* visual)
{
    ANN(visual);
    return visual->depth_test_enabled &&
           (visual->alpha_mode == DVZ_ALPHA_OPAQUE || visual->alpha_mode == DVZ_ALPHA_MASK);
}



/**
 * Remove nodes appended by a failed family contribution.
 *
 * @param plan shared identity plan
 * @param count node count to restore
 */
static void _identity_plan_truncate(DvzFramePlan* plan, uint32_t count)
{
    ANN(plan);
    while (plan->count > count)
    {
        DvzFramePlanNode* node = &plan->nodes[plan->count - 1];
        if (node->type == DVZ_FRAME_PLAN_NODE_UPLOAD)
        {
            dvz_free(node->u.upload.owned_data);
            node->u.upload.owned_data = NULL;
        }
        dvz_memset(node, sizeof(*node), 0, sizeof(*node));
        plan->count--;
    }
}



/**
 * Release per-slot scratch storage.
 *
 * @param slots identity slots
 * @param count slot count
 */
static void _identity_slots_destroy(DvzQueryIdentitySlot* slots, uint32_t count)
{
    if (slots == NULL)
        return;
    for (uint32_t i = 0; i < count; i++)
        _scene_query_scratch_destroy(&slots[i].plan.scratch);
    dvz_free(slots);
}



/**
 * Return the slot owning one read-back token.
 *
 * @param slots identity slots
 * @param count slot count
 * @param token read-back token, nonzero
 * @return the owning slot, or NULL
 */
static DvzQueryIdentitySlot*
_identity_slot_for_token(DvzQueryIdentitySlot* slots, uint32_t count, uint32_t token)
{
    for (uint32_t i = 0; i < count; i++)
    {
        DvzQueryIdentitySlot* slot = &slots[i];
        if (!slot->contributed || slot->identity.token_count == 0)
            continue;
        uint64_t first = slot->identity.token_base;
        if ((uint64_t)token >= first && (uint64_t)token < first + slot->identity.token_count)
            return slot;
    }
    return NULL;
}



/**
 * Return whether a family supports a profile for one visual and target.
 *
 * @param ops family query operations
 * @param ctx build context template
 * @param target target to test
 * @param profile selected profile
 * @return whether the family can build that payload
 */
static bool _identity_supports_profile(
    const DvzSceneQueryFamilyOps* ops, const DvzSceneQueryBuildContext* ctx,
    DvzSceneTargetKind target, DvzQueryProfile profile)
{
    DvzPendingQueryRequest pending = *ctx->pending;
    pending.request.target = target;
    DvzSceneQueryBuildContext sample_ctx = *ctx;
    sample_ctx.pending = &pending;
    return ops->supports_profile != NULL ? ops->supports_profile(&sample_ctx, profile)
                                         : profile == DVZ_QUERY_PROFILE_U32_R32;
}



/**
 * Collect the identity participants of one panel request.
 *
 * @param figure the figure
 * @param pending pending query request
 * @param capability capability bit required by the request target
 * @param profile selected query profile
 * @param layouts request-scoped panel layouts
 * @param slots output slots, sized for the panel visual count
 * @param out_count output participant count
 * @param out_selectable_count output selectable participant count
 * @param out_status terminal status when collection fails closed, UNKNOWN otherwise
 * @param out_visual visual responsible for a terminal status
 * @return false when an eligible visual cannot contribute, so the legacy route must answer
 */
static bool _identity_collect(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, uint32_t capability,
    DvzQueryProfile profile, DvzPathEnvelopeLayoutScope* layouts, DvzQueryIdentitySlot* slots,
    uint32_t* out_count, uint32_t* out_selectable_count, DvzQueryStatus* out_status,
    DvzVisual** out_visual)
{
    ANN(pending);
    ANN(slots);
    ANN(out_count);
    ANN(out_selectable_count);
    ANN(out_status);
    *out_status = DVZ_QUERY_STATUS_UNKNOWN;
    const DvzPanel* panel = pending->panel;
    DvzSceneQueryBuildContext sample_ctx = {
        .figure = figure,
        .panel = pending->panel,
        .pending = pending,
        .profile = profile,
        .layouts = layouts,
    };
    uint32_t order[DVZ_SCENE_MAX_VISUALS] = {0};
    _scene_panel_visual_order(panel, order);
    uint32_t count = 0;
    uint32_t selectable_count = 0;
    for (uint32_t oi = 0; oi < panel->visual_count; oi++)
    {
        const DvzPanelAttach* attach = &panel->visuals[order[oi]];
        DvzVisual* visual = attach->visual;
        if (visual == NULL || !visual->visible || visual->paint ||
            attach->controller_mode == DVZ_CONTROLLER_FIXED ||
            !_dvz_scene_query_material_contributes(visual))
        {
            continue;
        }

        sample_ctx.visual = visual;
        sample_ctx.attach = attach;
        const DvzSceneQueryFamilyOps* ops = NULL;
        if (pending->navigation_depth)
            ops = _dvz_scene_query_family_ops_for_navigation_depth(
                panel, visual, &pending->request);
        else if ((visual->query_capabilities & capability) != 0)
            ops = _dvz_scene_query_family_ops_for_attach(
                panel, visual, attach, &pending->request);
        if (ops != NULL && ops->build != NULL && ops->decode != NULL)
        {
            /* An eligible visual whose current coverage its family rejects (for instance a
             * stroke-styled point) fails closed. Any other eligible visual the identity pass
             * cannot draw (volume, image, labels, ...) keeps the established per-family route
             * for the whole request. */
            if (!_identity_family_supported(ops, visual))
            {
                DvzQueryStatus status = DVZ_QUERY_STATUS_UNKNOWN;
                if (ops->identity_supported != NULL && ops->reject_unsupported != NULL &&
                    ops->reject_unsupported(visual, &pending->request, &status))
                {
                    *out_status = status;
                    *out_visual = visual;
                }
                return false;
            }
            /* An attachment drawn without item identity (a path envelope) takes part as a
             * blocker that reports its representation. */
            DvzQueryStatus representation = DVZ_QUERY_STATUS_UNKNOWN;
            if (ops->representation_status != NULL &&
                ops->representation_status(&sample_ctx, &representation))
            {
                if (!_identity_supports_profile(ops, &sample_ctx, DVZ_SCENE_TARGET_ITEM, profile))
                {
                    *out_status = DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE;
                    *out_visual = visual;
                    return false;
                }
                slots[count] = (DvzQueryIdentitySlot){
                    .visual = visual, .attach = attach, .ops = ops, .blocker = true,
                    .blocker_status = representation, .query_frame_geometry = true,
                    .target = DVZ_SCENE_TARGET_ITEM};
                count++;
                continue;
            }
            /* A participant without the selected payload cannot be arbitrated on depth. */
            if (!_identity_supports_profile(ops, &sample_ctx, pending->request.target, profile))
            {
                *out_status = DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE;
                *out_visual = visual;
                return false;
            }
            slots[count] = (DvzQueryIdentitySlot){
                .visual = visual, .attach = attach, .ops = ops,
                .target = pending->request.target};
            count++;
            selectable_count++;
            continue;
        }

        /* Navigation depth considers only the visuals that supply GPU pan depth. */
        if (pending->navigation_depth)
            continue;

        /* Nonselectable or target-incompatible visible opaque content occludes as a blocker. */
        if (!_identity_visual_occludes(visual))
            continue;
        const DvzSceneQueryFamilyOps* type_ops =
            _dvz_scene_query_registry_find_visual_type(visual->type);
        if (!_identity_family_supported(type_ops, visual))
            continue;
        /* Blockers draw their family's native item geometry, or faces when only faces carry
         * the selected payload. A blocker that cannot write the payload fails closed. */
        DvzSceneTargetKind blocker_target = DVZ_SCENE_TARGET_ITEM;
        if (!_identity_supports_profile(type_ops, &sample_ctx, blocker_target, profile))
            blocker_target = DVZ_SCENE_TARGET_FACE;
        if (!_identity_supports_profile(type_ops, &sample_ctx, blocker_target, profile))
        {
            *out_status = DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE;
            *out_visual = visual;
            return false;
        }
        slots[count] = (DvzQueryIdentitySlot){
            .visual = visual, .attach = attach, .ops = type_ops, .blocker = true,
            .target = blocker_target};
        count++;
    }
    *out_count = count;
    *out_selectable_count = selectable_count;
    return true;
}



/**
 * Resolve the result of a read-back identity token.
 *
 * @param figure the figure
 * @param pending pending request
 * @param slots identity slots
 * @param count slot count
 * @param token read-back token
 * @param out_result output result
 * @param out_attach output attachment of the frontmost slot, may be NULL
 */
static void _identity_decode(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, DvzQueryIdentitySlot* slots,
    uint32_t count, const uint32_t payload[2], uint32_t payload_size, DvzQueryResult* out_result,
    const DvzPanelAttach** out_attach)
{
    uint32_t token = payload[0];
    ANN(figure);
    ANN(pending);
    ANN(out_result);
    DvzQueryIdentitySlot* slot = token != 0 ? _identity_slot_for_token(slots, count, token) : NULL;
    if (slot == NULL)
    {
        if (token != 0)
        {
            log_error("scene query identity token %u is outside the frozen token map", token);
            out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
            return;
        }
        DvzVisual* candidate = _dvz_scene_query_candidate_visual(
            pending->panel, _dvz_scene_query_target_capability(pending->request.target));
        out_result->visual_id =
            candidate != NULL ? _scene_visual_public_id(figure->scene, candidate) : 0;
        out_result->status = DVZ_QUERY_STATUS_MISS;
        return;
    }

    out_result->visual_id = _scene_visual_public_id(figure->scene, slot->visual);
    out_result->visual_family = slot->ops->family;
    if (out_attach != NULL)
        *out_attach = slot->attach;
    if (slot->blocker)
    {
        /* Foreground content that cannot answer this target hides everything behind it. */
        out_result->hit = false;
        out_result->status = slot->blocker_status != DVZ_QUERY_STATUS_UNKNOWN
                                 ? slot->blocker_status
                                 : DVZ_QUERY_STATUS_UNSUPPORTED_TARGET;
        return;
    }

    /* The family decodes its own one-based identity; an RG32 depth word passes through. */
    uint32_t local[2] = {token - slot->identity.token_base + 1u, payload[1]};
    DvzSceneQueryDecodeContext decode = {
        .build = &slot->build,
        .plan = &slot->plan,
        .bytes = (const uint8_t*)local,
        .byte_size = payload_size,
    };
    if (!slot->ops->decode(&decode, out_result))
    {
        out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
        return;
    }
    if (slot->ops->readout != NULL)
    {
        DvzSceneQueryReadoutContext readout = {.build = &slot->build, .plan = &slot->plan};
        if (!slot->ops->readout(&readout, out_result))
            out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
    }
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Identity-support hook for families whose query builder always supports shared contributions.
 *
 * @param visual retained visual
 * @return true
 */
bool _dvz_scene_query_identity_always(const DvzVisual* visual)
{
    (void)visual;
    return true;
}



/**
 * Return whether the visual's effective material alpha permits any coverage.
 *
 * @param visual retained visual
 * @return false when material opacity or base alpha makes every fragment transparent
 */
bool _dvz_scene_query_material_contributes(const DvzVisual* visual)
{
    ANN(visual);
    DvzVisualLowering lowering = {0};
    const DvzVisualFamilyOps* ops = _scene_visual_family_ops(visual->type);
    const DvzSceneQueryFamilyOps* query_ops =
        _dvz_scene_query_registry_find_visual_type(visual->type);
    if (query_ops != NULL && query_ops->material_alpha_applies != NULL &&
        !query_ops->material_alpha_applies(visual))
        return true;
    if (ops != NULL && ops->supports_material &&
        _scene_visual_lowering_resolve(visual, &lowering) && lowering.needs_material_params &&
        (visual->material.opacity <= 0 || visual->material.base_color_factor[3] <= 0))
    {
        return false;
    }
    return true;
}



/**
 * Select the visuals of a multi-visual identity pass.
 *
 * @param figure parent figure
 * @param pending pending request, copied into the pass
 * @param profile selected query profile
 * @param layouts request-scoped panel layouts, borrowed for this call
 * @param out_result terminal result when the selection fails closed
 * @param out_pass pass receiving the selected participants and blockers
 * @return DECLINED for the per-family route, ANSWERED for a terminal result, READY to build
 */
DvzSceneQueryIdentityStep _dvz_scene_query_identity_select(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, DvzQueryProfile profile,
    DvzPathEnvelopeLayoutScope* layouts, DvzQueryResult* out_result,
    DvzSceneQueryIdentityPass* out_pass)
{
    ANN(figure);
    ANN(pending);
    ANN(pending->panel);
    ANN(out_result);
    ANN(out_pass);
    *out_pass = (DvzSceneQueryIdentityPass){0};

    const DvzPanel* panel = pending->panel;
    uint32_t capability = _dvz_scene_query_target_capability(pending->request.target);
    const bool with_depth = profile == DVZ_QUERY_PROFILE_U64_RG32 &&
                            pending->request.target == DVZ_SCENE_TARGET_FACE;
    // A configured disc can reuse the identity pass's GPU buffers even when it
    // is the only selectable attachment. Other single-family routes stay unchanged.
    const DvzVisual* only = panel->visual_count == 1 ? panel->visuals[0].visual : NULL;
    const bool single_disc = only != NULL && only->family_state != NULL &&
                             _visual_family_state(only)->marker_pick.enabled &&
                             pending->request.target == DVZ_SCENE_TARGET_ITEM &&
                             pending->request.hit_policy == DVZ_QUERY_HIT_FRONTMOST;
    if ((profile != DVZ_QUERY_PROFILE_U32_R32 && !with_depth) ||
        (capability == 0 && !pending->navigation_depth) ||
        !_identity_target_supported(pending->request.target) ||
        (panel->visual_count < 2 && !single_disc))
    {
        return DVZ_SCENE_QUERY_IDENTITY_DECLINED;
    }

    DvzQueryIdentitySlot* slots = NULL;
    if (!_dvz_scene_query_alloc(
            "identity", (void**)&slots, panel->visual_count, sizeof(DvzQueryIdentitySlot)))
    {
        return DVZ_SCENE_QUERY_IDENTITY_DECLINED;
    }
    uint32_t count = 0;
    uint32_t selectable_count = 0;
    DvzQueryStatus collect_status = DVZ_QUERY_STATUS_UNKNOWN;
    DvzVisual* collect_visual = NULL;
    bool collected = _identity_collect(
        figure, pending, capability, profile, layouts, slots, &count, &selectable_count,
        &collect_status, &collect_visual);
    if (!collected && collect_status != DVZ_QUERY_STATUS_UNKNOWN)
    {
        dvz_free(slots);
        out_result->status = collect_status;
        out_result->hit = false;
        if (collect_visual != NULL)
            out_result->visual_id = _scene_visual_public_id(figure->scene, collect_visual);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    if (!collected || selectable_count == 0 || (count < 2 && !single_disc))
    {
        dvz_free(slots);
        return DVZ_SCENE_QUERY_IDENTITY_DECLINED;
    }
    /* Only the frontmost visible identity is arbitrated on depth; other hit policies would
     * need every covered identity, which one shared target cannot return. */
    if (pending->request.hit_policy != DVZ_QUERY_HIT_FRONTMOST)
    {
        out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_TARGET;
        dvz_free(slots);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }

    out_pass->figure = figure;
    out_pass->pending = *pending;
    out_pass->profile = profile;
    out_pass->slots = slots;
    out_pass->count = count;
    out_pass->payload_format = with_depth ? DVZ_FORMAT_R32G32_UINT : DVZ_FORMAT_R32_UINT;
    out_pass->payload_size = with_depth ? 2 * sizeof(uint32_t) : sizeof(uint32_t);
    return DVZ_SCENE_QUERY_IDENTITY_READY;
}



/**
 * Build the shared identity plan of a selected pass.
 *
 * On ANSWERED the pass is destroyed. On READY `pass->plan` holds one render node, one identity
 * target and the readback of its one-texel payload.
 *
 * @param pass selected pass
 * @param executor request executor providing timing counters
 * @param caps capability snapshot used by family builds
 * @param request_ndc request position in panel NDC
 * @param layouts request-scoped panel layouts, borrowed for this call and not kept in the pass
 * @param out_result terminal result when the build ends the request
 * @return DECLINED, ANSWERED or READY
 */
DvzSceneQueryIdentityStep _dvz_scene_query_identity_build(
    DvzSceneQueryIdentityPass* pass, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const vec2 request_ndc,
    DvzPathEnvelopeLayoutScope* layouts, DvzQueryResult* out_result)
{
    ANN(pass);
    ANN(pass->figure);
    ANN(pass->slots);
    ANN(executor);
    ANN(caps);
    ANN(request_ndc);
    ANN(out_result);
    DvzFigure* figure = pass->figure;
    const DvzPendingQueryRequest* pending = &pass->pending;
    DvzQueryIdentitySlot* slots = pass->slots;
    const uint32_t count = pass->count;

    if (!_dvz_scene_query_target_extent(
            figure, pending->panel, &pass->target_width, &pass->target_height))
    {
        _dvz_scene_query_identity_pass_destroy(pass);
        return DVZ_SCENE_QUERY_IDENTITY_DECLINED;
    }
    DvzFramePlan* plan = dvz_frame_plan("figure.query.identity", pending->request.request_id);
    if (plan == NULL)
    {
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _dvz_scene_query_identity_pass_destroy(pass);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    pass->plan = plan;

    /* Build every contribution in draw order with a frozen, compact token range. */
    uint64_t phase_start = executor->timing_enabled ? dvz_time_monotonic_ns() : 0;
    uint64_t next_base = 1;
    uint32_t contributed = 0;
    bool overflow = false;
    DvzQueryStatus failure_status = DVZ_QUERY_STATUS_UNKNOWN;
    DvzQueryIdentitySlot* failed_slot = NULL;
    for (uint32_t i = 0; i < count && !overflow; i++)
    {
        DvzQueryIdentitySlot* slot = &slots[i];
        if (next_base > UINT32_MAX)
        {
            overflow = true;
            break;
        }
        slot->pending = *pending;
        slot->pending.request.target = slot->target;
        slot->identity = (DvzSceneQueryIdentity){
            .retained_geometry = pass->retain_geometry_slots && i < DVZ_QUERY_GEOMETRY_SLOTS
                                     ? &executor->geometry_slots[i]
                                     : NULL,
            .plan = plan,
            .token_base = (uint32_t)next_base,
            .blocker = slot->blocker,
            .metadata = &slot->metadata,
        };
        dvz_snprintf(
            slot->identity.prefix, sizeof(slot->identity.prefix), "q%u_%s", i,
            slot->ops->name != NULL ? slot->ops->name : "visual");
        slot->build = (DvzSceneQueryBuildContext){
            .figure = figure,
            .panel = pending->panel,
            .visual = slot->visual,
            .attach = slot->attach,
            .executor = executor,
            .pending = &slot->pending,
            .caps = caps,
            .profile = pass->profile,
            .identity = &slot->identity,
            .layouts = layouts,
        };
        slot->build.request_ndc[0] = request_ndc[0];
        slot->build.request_ndc[1] = request_ndc[1];

        uint32_t node_count = plan->count;
        bool built = slot->ops->build(&slot->build, &slot->plan);
        if (slot->identity.overflow)
            overflow = true;
        if (!built && slot->plan.failure_status != DVZ_QUERY_STATUS_UNKNOWN)
        {
            // A missing blocker after a real build failure must not reveal content behind it.
            failure_status = slot->plan.failure_status;
            failed_slot = slot;
            break;
        }
        if (!built || !slot->identity.contributed)
        {
            /* Empty or invalid content contributes neither identity nor depth. */
            _identity_plan_truncate(plan, node_count);
            _scene_query_scratch_destroy(&slot->plan.scratch);
            continue;
        }
        slot->contributed = true;
        slot->node_slot = contributed++;
        next_base += slot->identity.token_count;
        executor->last_timing.derived_vertex_count += slot->plan.derived_vertex_count;
        executor->last_timing.static_upload_bytes += slot->plan.static_upload_bytes;
        executor->last_timing.retained_resource_bytes += slot->plan.retained_resource_bytes;
        if (slot->plan.static_cache_key_count == 0 || slot->plan.static_upload_bytes > 0)
            executor->last_timing.static_upload_count++;
    }
    /* The pass outlives this call (browser decode is asynchronous): drop the borrowed scope. */
    for (uint32_t i = 0; i < count; i++)
        slots[i].build.layouts = NULL;
    if (executor->timing_enabled)
        executor->last_timing.build_ns += dvz_time_monotonic_ns() - phase_start;

    if (failure_status != DVZ_QUERY_STATUS_UNKNOWN)
    {
        out_result->hit = false;
        out_result->status = failure_status;
        out_result->visual_id = _scene_visual_public_id(figure->scene, failed_slot->visual);
        out_result->visual_family = failed_slot->ops->family;
        _dvz_scene_query_identity_pass_destroy(pass);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    if (overflow)
    {
        log_error(
            "scene query request %" PRIu64 " identity token range exceeds 32 bits",
            pending->request.request_id);
        out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
        _dvz_scene_query_identity_pass_destroy(pass);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    if (contributed == 0)
    {
        const uint32_t none[2] = {0, 0};
        _dvz_scene_query_identity_finish(pass, none, pass->payload_size, out_result, NULL);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }

    /* One render node, one identity target and its transient depth buffer for all visuals. */
    bool ok = dvz_frame_plan_render_panel(
        plan, "panel.query", "target.query", true,
        (DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    for (uint32_t i = 0; ok && i < count; i++)
    {
        DvzQueryIdentitySlot* slot = &slots[i];
        if (!slot->contributed)
            continue;
        ok = dvz_frame_plan_render_visual(plan, slot->identity.prefix) &&
             dvz_frame_plan_render_visual_metadata(plan, &slot->metadata);
        if (!ok)
            break;
        uint32_t token_flags = 0;
        if (slot->identity.draw_index_tokens)
        {
            token_flags = ((slot->identity.token_base - 1u) << DVZ_SCENE_QUERY_TOKEN_SHIFT) |
                          (slot->blocker ? DVZ_SCENE_QUERY_TOKEN_BLOCKER_BIT : 0u);
        }
        _dvz_scene_query_apply_identity_state(
            plan, pending->panel, slot->visual, slot->attach, slot->node_slot, request_ndc,
            !slot->query_frame_geometry, pass->target_width, pass->target_height, token_flags);
        if (slot->identity.physical_pixel_frame)
        {
            DvzFramePlanNode* render = dvz_frame_plan_last_render_node(plan);
            DvzMVP pixel = slot->identity.pixel_mvp;
            pixel.flags = (pixel.flags & DVZ_SCENE_QUERY_TOKEN_FLAGS_MASK) | token_flags;
            render->u.render.visual_mvp[slot->node_slot] = pixel;
        }
    }
    ok = ok && _dvz_scene_query_plan_append_readback_format(
                   plan, pending->request.request_id, pass->payload_format);
    if (!ok || !dvz_frame_plan_render_metadata_complete(plan))
    {
        log_error(
            "scene query request %" PRIu64 " failed to assemble the identity readback plan",
            pending->request.request_id);
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _dvz_scene_query_identity_pass_destroy(pass);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    return DVZ_SCENE_QUERY_IDENTITY_READY;
}



/**
 * Decode the identity or identity/depth payload of a built pass, then destroy the pass.
 *
 * @param pass built pass
 * @param payload payload words, at least `pass->payload_size` bytes
 * @param payload_size payload byte size
 * @param out_result output result
 * @param out_attach output attachment of the frontmost slot, may be NULL
 */
void _dvz_scene_query_identity_finish(
    DvzSceneQueryIdentityPass* pass, const uint32_t* payload, uint32_t payload_size,
    DvzQueryResult* out_result, const DvzPanelAttach** out_attach)
{
    ANN(pass);
    ANN(payload);
    ANN(out_result);
    const uint32_t words[2] = {
        payload[0], payload_size >= 2 * sizeof(uint32_t) ? payload[1] : 0u};
    _identity_decode(
        pass->figure, &pass->pending, pass->slots, pass->count, words, payload_size, out_result,
        out_attach);
    _dvz_scene_query_identity_pass_destroy(pass);
}



/**
 * Release the plan and per-visual scratch of an identity pass.
 *
 * @param pass pass, reset to empty
 */
void _dvz_scene_query_identity_pass_destroy(DvzSceneQueryIdentityPass* pass)
{
    if (pass == NULL)
        return;
    if (pass->plan != NULL)
        dvz_frame_plan_destroy(pass->plan);
    if (pass->slots != NULL)
        _identity_slots_destroy(pass->slots, pass->count);
    *pass = (DvzSceneQueryIdentityPass){0};
}



/**
 * Answer a multi-visual request with one native identity pass.
 *
 * @param figure parent figure
 * @param runtime native DRP2 runtime
 * @param executor request executor owning retained query objects
 * @param caps capability snapshot
 * @param pending pending request
 * @param request_ndc request position in panel NDC
 * @param profile selected query profile
 * @param layouts request-scoped panel layouts
 * @param out_result output result
 * @param out_attach output attachment of the frontmost slot, may be NULL
 * @return false when the per-family route must answer
 */
bool _dvz_scene_query_identity_process(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const DvzPendingQueryRequest* pending,
    const vec2 request_ndc, DvzQueryProfile profile, DvzPathEnvelopeLayoutScope* layouts,
    DvzQueryResult* out_result, const DvzPanelAttach** out_attach)
{
    ANN(figure);
    ANN(executor);
    ANN(caps);
    ANN(pending);
    ANN(request_ndc);
    ANN(out_result);

    DvzSceneQueryIdentityPass pass = {0};
    DvzSceneQueryIdentityStep step =
        _dvz_scene_query_identity_select(figure, pending, profile, layouts, out_result, &pass);
    if (step != DVZ_SCENE_QUERY_IDENTITY_READY)
        return step == DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    if (runtime == NULL)
    {
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _dvz_scene_query_identity_pass_destroy(&pass);
        return true;
    }
    /* Retained DRP2 objects of a per-family plan, or of an identity pass with another payload,
     * have another plan shape and format; rebuild them for this pass. */
    if (!executor->active_query_composed || executor->active_query_profile != profile)
        _scene_request_executor_destroy(executor);
    if (!_scene_request_executor_prepare(executor, runtime))
    {
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _dvz_scene_query_identity_pass_destroy(&pass);
        return true;
    }
    executor->active_query_composed = true;
    executor->active_query_family = DVZ_SCENE_VISUAL_FAMILY_NONE;
    executor->active_query_target = pending->request.target;
    executor->active_query_profile = profile;

    // Only the synchronous native executor retains the per-slot geometry resources.
    pass.retain_geometry_slots = true;
    step = _dvz_scene_query_identity_build(
        &pass, executor, caps, request_ndc, layouts, out_result);
    if (step != DVZ_SCENE_QUERY_IDENTITY_READY)
        return step == DVZ_SCENE_QUERY_IDENTITY_ANSWERED;

    uint32_t payload[2] = {0, 0};
    bool executed = false;
    bool ok = _dvz_scene_query_execute_readback(
        figure->scene, executor, caps, pass.plan, pass.target_width, pass.target_height,
        pass.payload_format, (uint8_t*)payload, pass.payload_size, &executed);
    // A failed execution may have overwritten any subset of the previous buffers.
    // Publish only the entries present in a successfully executed pass.
    for (uint32_t i = 0; i < DVZ_QUERY_GEOMETRY_SLOTS; i++)
    {
        DvzQueryGeometrySlot* entry = &executor->geometry_slots[i];
        *entry = (DvzQueryGeometrySlot){0};
        if (!ok || i >= pass.count)
            continue;
        const DvzQueryIdentitySlot* slot = &pass.slots[i];
        if (!slot->contributed ||
            slot->plan.static_cache_key_count != DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT)
            continue;
        entry->visual_id = slot->visual->id;
        entry->vertex_count = slot->metadata.vertex_count;
        entry->index_count = slot->metadata.index_count;
        entry->target = slot->target;
        entry->blocker = slot->blocker;
        entry->token_base = slot->identity.token_base;
        entry->token_count = slot->identity.token_count;
        for (uint32_t k = 0; k < DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT; k++)
            entry->versions[k] = slot->plan.static_cache_keys[k];
    }
    if (!ok)
    {
        out_result->status =
            executed ? DVZ_QUERY_STATUS_READBACK_FAILED : DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _dvz_scene_query_identity_pass_destroy(&pass);
        return true;
    }

    uint64_t phase_start = executor->timing_enabled ? dvz_time_monotonic_ns() : 0;
    _dvz_scene_query_identity_finish(&pass, payload, pass.payload_size, out_result, out_attach);
    if (executor->timing_enabled)
        executor->last_timing.decode_ns += dvz_time_monotonic_ns() - phase_start;
    return true;
}
