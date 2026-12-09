/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Ordered paint query pass                                                                     */
/*************************************************************************************************/

/*
 * Paint is composited after world content, without scene depth, in the normalized
 * (z_layer, parent, item, role, source) order of the visible frame. This pass draws every
 * contributing paint role into one request-centred identity target in that order, with depth
 * testing disabled, so the last covered fragment with positive effective alpha wins. Each
 * semantic region owns one frame-scoped token; decode resolves it through a lookup table
 * frozen at build time to the region index and its 64-bit user ID.
 *
 * Polygon fill (mesh) and stroke (path) roles are supported. Any other drawable paint (for
 * instance an admitted image), a fixed-controller paint attachment, or a request the pass
 * cannot answer (non-item targets, navigation depth, other profiles or hit policies) returns
 * an explicit status for the whole panel and never exposes content below the paint.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "_scene.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_time_utils.h"
#include "domain/polygon_internal.h"
#include "internal.h"
#include "registry/registry.h"
#include "scene_emit/panel_render_plan.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct
{
    DvzVisual* visual;
    const DvzPanelAttach* attach;
    const DvzSceneQueryFamilyOps* ops;
    const DvzComposite* composite;
    bool stroke;
    bool blocker; /* covers without the requested capability */
    uint32_t region_count;
    uint64_t* user_ids;     /* frame-scoped region lookup table */
    uint32_t* index_buffer; /* fill: identity indices over the draw-ordered expansion */
    uint32_t node_slot;
    DvzPendingQueryRequest pending;
    DvzSceneQueryBuildContext build;
    DvzSceneQueryPlan plan;
    DvzSceneQueryIdentity identity;
    DvzFramePlanVisualMeta metadata;
} DvzPaintQuerySlot;



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return whether paint has any contribution that is not provably transparent.
 *
 * @param visual visible drawable paint visual
 * @return whether its spans and effective material alpha permit coverage
 */
bool _dvz_scene_query_paint_contributes(const DvzVisual* visual)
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
 * Release per-slot storage.
 *
 * @param slots paint slots
 * @param count slot count
 */
static void _paint_slots_destroy(DvzPaintQuerySlot* slots, uint32_t count)
{
    if (slots == NULL)
        return;
    for (uint32_t i = 0; i < count; i++)
    {
        _scene_query_scratch_destroy(&slots[i].plan.scratch);
        dvz_free(slots[i].user_ids);
        dvz_free(slots[i].index_buffer);
    }
    dvz_free(slots);
}



/**
 * Answer the whole panel with an explicit unsupported status.
 *
 * @param figure the figure
 * @param visual paint visual responsible for the status
 * @param status terminal status
 * @param reason diagnostic reason
 * @param out_result output result
 * @return true
 */
static bool _paint_unsupported(
    DvzFigure* figure, const DvzVisual* visual, DvzQueryStatus status, const char* reason,
    DvzQueryResult* out_result)
{
    log_debug("paint query: %s", reason);
    out_result->hit = false;
    out_result->status = status;
    out_result->visual_id = visual != NULL ? _scene_visual_public_id(figure->scene, visual) : 0;
    return true;
}



/**
 * Return the region whose index range contains one draw-order index position.
 *
 * Region spans are laid out in region order over one shared index buffer. Disabled regions keep
 * their first index with a zero count, so the owner is the last region starting at or before
 * the position.
 *
 * @param visual paint role carrying one draw span per region
 * @param position index position
 * @return region index
 */
static uint32_t _paint_region_at(const DvzVisual* visual, uint64_t position)
{
    uint32_t lo = 0;
    uint32_t hi = visual->draw_span_count;
    while (hi - lo > 1)
    {
        uint32_t mid = lo + (hi - lo) / 2;
        if ((uint64_t)visual->draw_spans[mid].first_index <= position)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}



/**
 * Rewrite one role's family tokens as region tokens and freeze its region lookup table.
 *
 * @param slot paint slot after a successful family build
 * @return false when the family geometry does not match the visible draw order
 */
static bool _paint_rewrite_tokens(DvzPaintQuerySlot* slot)
{
    DvzVisual* visual = slot->visual;
    DvzSceneQueryScratch* scratch = &slot->plan.scratch;
    const uint32_t base = slot->identity.token_base;
    uint64_t index_count = 0;
    if (slot->stroke)
    {
        // Path stroke queries emit four vertices and six indices per drawn segment, as rendered.
        if (scratch->query_ids == NULL || scratch->query_path_flags == NULL ||
            slot->plan.representation_blocker || slot->metadata.index_count == 0 ||
            slot->metadata.vertex_count % 4 != 0)
            return false;
        index_count = slot->metadata.index_count;
        for (uint64_t v = 0; v < slot->metadata.vertex_count; v++)
        {
            if (scratch->query_ids[v] == 0)
                continue;
            uint32_t region = _paint_region_at(visual, 6 * (v / 4));
            scratch->query_ids[v] = slot->blocker ? base : base + region;
        }
    }
    else
    {
        // Untextured mesh queries expand triangles in index order: vertex i is index position i.
        if (scratch->query_identity == NULL ||
            slot->metadata.topology != DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ||
            slot->metadata.vertex_count == 0 || slot->metadata.index_count != 0)
            return false;
        index_count = slot->metadata.vertex_count;
        for (uint64_t i = 0; i < index_count; i++)
        {
            if (scratch->query_identity[i].id == 0)
                continue;
            uint32_t region = _paint_region_at(visual, i);
            scratch->query_identity[i].id = slot->blocker ? base : base + region;
        }
    }
    for (uint32_t j = 0; j < visual->draw_span_count; j++)
    {
        const DvzVisualDrawSpan* span = &visual->draw_spans[j];
        if (span->index_count > 0 &&
            (uint64_t)span->first_index + span->index_count > index_count)
            return false;
    }
    slot->identity.token_count = slot->blocker ? 1u : slot->region_count;
    if (slot->blocker)
        return true;
    slot->user_ids = dvz_calloc(slot->region_count, sizeof(uint64_t));
    if (slot->user_ids == NULL)
        return false;
    for (uint32_t r = 0; r < slot->region_count; r++)
        slot->user_ids[r] = _scene_polygon_paint_region_user_id(slot->composite, r);
    return true;
}



/**
 * Make a fill contribution indexed so the ordered draw spans can select its regions.
 *
 * @param slot fill slot after token rewriting
 * @param plan shared paint plan
 * @return whether the identity index buffer was appended
 */
static bool _paint_fill_index(DvzPaintQuerySlot* slot, DvzFramePlan* plan)
{
    const uint32_t count = slot->metadata.vertex_count;
    slot->index_buffer = dvz_calloc(count, sizeof(uint32_t));
    if (slot->index_buffer == NULL)
        return false;
    for (uint32_t i = 0; i < count; i++)
        slot->index_buffer[i] = i;
    char index_id[DVZ_SCENE_LABEL_SIZE];
    _dvz_scene_query_resource_id(&slot->build, "paint_index", index_id, sizeof(index_id));
    if (!dvz_frame_plan_upload_bytes(
            plan, index_id, 0, (uint64_t)count * sizeof(uint32_t), "index", slot->index_buffer))
        return false;
    DvzFramePlanNode* node = &plan->nodes[plan->count - 1];
    node->u.upload.buffer_usage = DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_INDEX;
    node->u.upload.item_stride = sizeof(uint32_t);
    dvz_strlcpy(slot->metadata.index_id, index_id, sizeof(slot->metadata.index_id));
    slot->metadata.index_count = count;
    return true;
}



/**
 * Freeze the ordered draw spans of the paint render node.
 *
 * @param node paint render node
 * @param slots contributing slots, in node slot order
 * @param count slot count
 * @return whether the spans were built
 */
static bool _paint_node_spans(DvzFramePlanNode* node, DvzPaintQuerySlot* slots, uint32_t count)
{
    uint64_t total = 0;
    for (uint32_t i = 0; i < count; i++)
        total += slots[i].visual->draw_span_count;
    if (total == 0 || total > UINT32_MAX)
        return false;
    DvzOrderedPaintWork* work = dvz_calloc(total, sizeof(DvzOrderedPaintWork));
    DvzFramePlanDrawSpan* spans = dvz_calloc(total, sizeof(DvzFramePlanDrawSpan));
    if (work == NULL || spans == NULL)
    {
        dvz_free(work);
        dvz_free(spans);
        return false;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzVisual* visual = slots[i].visual;
        for (uint32_t j = 0; j < visual->draw_span_count; j++)
        {
            if (visual->draw_spans[j].index_count == 0)
                continue;
            work[n++] = _scene_ordered_paint_work(
                slots[i].attach, &visual->draw_spans[j], slots[i].node_slot, j);
        }
    }
    uint32_t merged = _scene_ordered_paint_spans(work, n, spans);
    dvz_free(work);
    if (merged == 0)
    {
        dvz_free(spans);
        return false;
    }
    node->u.render.draw_spans = spans;
    node->u.render.draw_span_count = merged;
    return true;
}



/**
 * Decode the winning paint token.
 *
 * @param figure the figure
 * @param slots paint slots
 * @param count slot count
 * @param token read-back token
 * @param out_result output result
 * @return false on a paint miss, so world content may answer
 */
static bool _paint_decode(
    DvzFigure* figure, const DvzPaintQuerySlot* slots, uint32_t count, uint32_t token,
    DvzQueryResult* out_result)
{
    if (token == 0)
        return false;
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzPaintQuerySlot* slot = &slots[i];
        uint64_t first = slot->identity.token_base;
        if (slot->identity.token_count == 0 || token < first ||
            (uint64_t)token >= first + slot->identity.token_count)
            continue;
        out_result->visual_id = _scene_visual_public_id(figure->scene, slot->visual);
        out_result->visual_family = slot->ops->family;
        if (slot->blocker)
        {
            // Covering paint that cannot answer this target hides everything below it.
            out_result->hit = false;
            out_result->status = DVZ_QUERY_STATUS_UNSUPPORTED_TARGET;
            return true;
        }
        uint32_t region = token - slot->identity.token_base;
        out_result->status = DVZ_QUERY_STATUS_HIT;
        out_result->hit = true;
        out_result->payload_version = 1;
        out_result->raw_target = DVZ_SCENE_TARGET_ITEM;
        out_result->raw_id = region;
        out_result->resolved_target = DVZ_SCENE_TARGET_ITEM;
        out_result->resolved_id = slot->user_ids[region];
        out_result->item_id = region;
        out_result->group_id = slot->user_ids[region];
        return true;
    }
    log_error("paint query token %u is outside the frozen token map", token);
    out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
    return true;
}



/**
 * Collect the contributing paint of one panel and check that the pass can answer it.
 *
 * @param figure the figure
 * @param pending pending request
 * @param profile selected profile
 * @param slots output slots, sized for the panel visual count
 * @param out_count output slot count
 * @param out_result terminal result when the request cannot be answered
 * @return true when `out_result` holds a terminal answer
 */
static bool _paint_collect(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, DvzQueryProfile profile,
    DvzPaintQuerySlot* slots, uint32_t* out_count, DvzQueryResult* out_result)
{
    const DvzPanel* panel = pending->panel;
    const DvzSceneTargetKind target = pending->request.target;
    uint32_t count = 0;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* attach = &panel->visuals[i];
        DvzVisual* visual = attach->visual;
        // Hidden, empty, span-disabled and zero-effective-alpha paint has no coverage.
        if (visual == NULL || !visual->paint ||
            !_scene_panel_render_visual_is_visible_drawable(visual) ||
            !_dvz_scene_query_paint_contributes(visual))
            continue;

        if (pending->navigation_depth)
            return _paint_unsupported(
                figure, visual, DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY,
                "paint supplies no navigation depth", out_result);
        if (target != DVZ_SCENE_TARGET_NONE && target != DVZ_SCENE_TARGET_ITEM &&
            target != DVZ_SCENE_TARGET_OBJECT)
            return _paint_unsupported(
                figure, visual, DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY,
                "paint answers semantic region (item) targets only", out_result);
        if (profile != DVZ_QUERY_PROFILE_U32_R32)
            return _paint_unsupported(
                figure, visual, DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE,
                "paint queries use the r32uint profile", out_result);
        if (pending->request.hit_policy != DVZ_QUERY_HIT_FRONTMOST)
            return _paint_unsupported(
                figure, visual, DVZ_QUERY_STATUS_UNSUPPORTED_TARGET,
                "paint queries return the topmost contribution only", out_result);
        if (attach->controller_mode == DVZ_CONTROLLER_FIXED)
            return _paint_unsupported(
                figure, visual, DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY,
                "fixed-controller paint is not composed by the query pass", out_result);

        bool stroke = false;
        const DvzComposite* composite =
            _scene_polygon_paint_owner(figure->scene, visual, &stroke);
        const DvzSceneQueryFamilyOps* ops =
            _dvz_scene_query_registry_find_visual_type(visual->type);
        const DvzVisualType expected = stroke ? DVZ_VISUAL_TYPE_PATH : DVZ_VISUAL_TYPE_MESH;
        uint32_t region_count =
            composite != NULL ? _scene_polygon_paint_region_count(composite) : 0;
        if (composite == NULL || visual->type != expected || ops == NULL || ops->build == NULL ||
            region_count == 0 || visual->draw_span_count != region_count)
        {
            // An admitted image or another paint family has no ordered query contribution.
            return _paint_unsupported(
                figure, visual, DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY,
                "this paint contribution has no ordered query route", out_result);
        }
        slots[count++] = (DvzPaintQuerySlot){
            .visual = visual,
            .attach = attach,
            .ops = ops,
            .composite = composite,
            .stroke = stroke,
            .blocker = (visual->query_capabilities & DVZ_QUERY_CAPABILITY_ITEM) == 0,
            .region_count = region_count,
        };
    }
    *out_count = count;
    return false;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Answer a request from the ordered paint of its panel.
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
 * @return false when no paint covers the request, so world content must answer
 */
bool _dvz_scene_query_paint_process(
    DvzFigure* figure, DvzDrp2Runtime* runtime, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, const DvzPendingQueryRequest* pending,
    const vec2 request_ndc, DvzQueryProfile profile, DvzPathEnvelopeLayoutScope* layouts,
    DvzQueryResult* out_result)
{
    ANN(figure);
    ANN(executor);
    ANN(caps);
    ANN(pending);
    ANN(pending->panel);
    ANN(request_ndc);
    ANN(out_result);
    const DvzPanel* panel = pending->panel;

    bool has_paint = false;
    for (uint32_t i = 0; i < panel->visual_count && !has_paint; i++)
        has_paint = panel->visuals[i].visual != NULL && panel->visuals[i].visual->paint;
    if (!has_paint)
        return false;

    // Answer the current semantic state: realize pending polygon edits, as the next frame will.
    _scene_prepare_composite_visuals(figure);

    DvzPaintQuerySlot* slots = NULL;
    if (!_dvz_scene_query_alloc(
            "paint", (void**)&slots, panel->visual_count, sizeof(DvzPaintQuerySlot)))
    {
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return true;
    }
    uint32_t count = 0;
    if (_paint_collect(figure, pending, profile, slots, &count, out_result))
    {
        dvz_free(slots);
        return true;
    }
    if (count == 0)
    {
        dvz_free(slots);
        return false;
    }
    if (runtime == NULL)
    {
        const DvzVisual* first = slots[0].visual;
        _paint_slots_destroy(slots, count);
        return _paint_unsupported(
            figure, first, DVZ_QUERY_STATUS_GPU_EXEC_FAILED,
            "paint queries require a GPU runtime", out_result);
    }

    uint32_t target_width = 0;
    uint32_t target_height = 0;
    DvzFramePlan* plan = NULL;
    if (!_dvz_scene_query_target_extent(figure, panel, &target_width, &target_height) ||
        (plan = dvz_frame_plan("figure.query.paint", pending->request.request_id)) == NULL)
    {
        _paint_slots_destroy(slots, count);
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return true;
    }

    /* Build every role with a compact, frame-scoped token range. */
    uint64_t phase_start = executor->timing_enabled ? dvz_time_monotonic_ns() : 0;
    uint64_t next_base = 1;
    DvzQueryStatus failure = DVZ_QUERY_STATUS_UNKNOWN;
    const DvzVisual* failed_visual = NULL;
    for (uint32_t i = 0; i < count && failure == DVZ_QUERY_STATUS_UNKNOWN; i++)
    {
        DvzPaintQuerySlot* slot = &slots[i];
        if (next_base + slot->region_count > UINT32_MAX)
        {
            failure = DVZ_QUERY_STATUS_DECODE_FAILED;
            failed_visual = slot->visual;
            break;
        }
        slot->pending = *pending;
        slot->pending.request.target = DVZ_SCENE_TARGET_ITEM;
        slot->identity = (DvzSceneQueryIdentity){
            .plan = plan,
            .token_base = (uint32_t)next_base,
            .metadata = &slot->metadata,
        };
        dvz_snprintf(slot->identity.prefix, sizeof(slot->identity.prefix), "p%u_paint", i);
        slot->build = (DvzSceneQueryBuildContext){
            .figure = figure,
            .panel = pending->panel,
            .visual = slot->visual,
            .executor = executor,
            .pending = &slot->pending,
            .caps = caps,
            .profile = profile,
            .identity = &slot->identity,
            .layouts = layouts,
        };
        slot->build.request_ndc[0] = request_ndc[0];
        slot->build.request_ndc[1] = request_ndc[1];
        bool built = slot->ops->build(&slot->build, &slot->plan) && slot->identity.contributed &&
                     !slot->identity.overflow && _paint_rewrite_tokens(slot) &&
                     (slot->stroke || _paint_fill_index(slot, plan));
        slot->build.layouts = NULL;
        if (!built)
        {
            // Drawable paint without a matching query contribution must not reveal what is below.
            failure = DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION;
            failed_visual = slot->visual;
            break;
        }
        // Paint never tests or writes scene depth, and the identity target is not blended.
        slot->metadata.depth_test_enabled = false;
        slot->metadata.alpha_mode = DVZ_ALPHA_OPAQUE;
        slot->node_slot = i;
        next_base += slot->identity.token_count;
        executor->last_timing.derived_vertex_count += slot->plan.derived_vertex_count;
        executor->last_timing.static_upload_bytes += slot->plan.static_upload_bytes;
        executor->last_timing.retained_resource_bytes += slot->plan.retained_resource_bytes;
        executor->last_timing.static_upload_count++;
    }
    if (executor->timing_enabled)
        executor->last_timing.build_ns += dvz_time_monotonic_ns() - phase_start;
    if (failure != DVZ_QUERY_STATUS_UNKNOWN)
    {
        dvz_frame_plan_destroy(plan);
        _paint_unsupported(
            figure, failed_visual, failure, "a paint role could not build its query contribution",
            out_result);
        _paint_slots_destroy(slots, count);
        return true;
    }

    /* One render node in paint order, without depth testing: the last covering token wins. */
    bool ok = dvz_frame_plan_render_panel(
        plan, "panel.query", "target.query", true,
        (DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1});
    for (uint32_t i = 0; ok && i < count; i++)
    {
        ok = dvz_frame_plan_render_visual(plan, slots[i].identity.prefix) &&
             dvz_frame_plan_render_visual_metadata(plan, &slots[i].metadata);
        if (ok)
            _dvz_scene_query_apply_identity_state(
                plan, pending->panel, slots[i].visual, slots[i].node_slot, request_ndc,
                target_width, target_height, 0);
    }
    DvzFramePlanNode* node = ok ? dvz_frame_plan_last_render_node(plan) : NULL;
    ok = ok && node != NULL && _paint_node_spans(node, slots, count) &&
         _dvz_scene_query_plan_append_readback_format(
             plan, pending->request.request_id, DVZ_FORMAT_R32_UINT) &&
         dvz_frame_plan_render_metadata_complete(plan);
    if (!ok)
    {
        log_error(
            "scene query request %" PRIu64 " failed to assemble the paint readback plan",
            pending->request.request_id);
        dvz_frame_plan_destroy(plan);
        _paint_slots_destroy(slots, count);
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return true;
    }

    /* Retained DRP2 objects of another plan shape or payload are rebuilt for this pass. */
    if (!executor->active_query_composed || executor->active_query_profile != profile)
        _scene_request_executor_destroy(executor);
    if (!_scene_request_executor_prepare(executor, runtime))
    {
        dvz_frame_plan_destroy(plan);
        _paint_slots_destroy(slots, count);
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return true;
    }
    executor->active_query_composed = true;
    executor->active_query_family = DVZ_SCENE_VISUAL_FAMILY_NONE;
    executor->active_query_target = pending->request.target;
    executor->active_query_profile = profile;

    uint32_t token = 0;
    bool executed = false;
    ok = _dvz_scene_query_execute_readback(
        figure->scene, executor, caps, plan, target_width, target_height, DVZ_FORMAT_R32_UINT,
        (uint8_t*)&token, sizeof(token), &executed);
    dvz_frame_plan_destroy(plan);
    if (!ok)
    {
        out_result->status =
            executed ? DVZ_QUERY_STATUS_READBACK_FAILED : DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _paint_slots_destroy(slots, count);
        return true;
    }
    phase_start = executor->timing_enabled ? dvz_time_monotonic_ns() : 0;
    bool answered = _paint_decode(figure, slots, count, token, out_result);
    if (executor->timing_enabled)
        executor->last_timing.decode_ns += dvz_time_monotonic_ns() - phase_start;
    _paint_slots_destroy(slots, count);
    return answered;
}
