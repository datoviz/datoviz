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
 * Polygon fill (mesh) and stroke (path) roles are supported. A family with a `paint_items` hook
 * contributes its rows instead: the family builds and decodes its own tokens, and a hit returns
 * the row. Any other drawable paint (for instance an admitted image), a fixed-controller paint
 * attachment, or a request the pass cannot answer (non-item targets, navigation depth, other
 * profiles or hit policies) returns an explicit status for the whole panel and never exposes
 * content below the paint.
 *
 * On a SOURCE panel, world attachments share the painter order of paint. Those of a `paint_items`
 * family join the pass, so a marker drawn over a stock batch also answers over it.
 */

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "_scene.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_time_utils.h"
#include "core/panel_layout_internal.h"
#include "domain/polygon_internal.h"
#include "frame_plan/emit.h"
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
    bool items;   /* the family owns row tokens and their decode; no composite regions */
    bool blocker; /* covers without the requested capability */
    DvzFramePlanViewportRect viewport_rect;
    DvzFramePlanClipRect clip_rect;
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
 * Return whether a panel has visible, contributing paint able to answer a query capability.
 *
 * A request that reaches the world routes with no capable world visual then missed this paint,
 * which is a miss rather than a panel without capable content. Provably transparent paint
 * counts as absent.
 *
 * @param panel the panel
 * @param capability query capability bit of the requested target
 * @return whether some visible, contributing paint has the capability
 */
bool _dvz_scene_query_paint_capable(const DvzPanel* panel, uint32_t capability)
{
    ANN(panel);
    for (uint32_t i = 0; capability != 0 && i < panel->visual_count; i++)
    {
        const DvzVisual* visual = panel->visuals[i].visual;
        if (visual != NULL && visual->visible && visual->paint &&
            (visual->query_capabilities & capability) != 0 &&
            _dvz_scene_query_paint_contributes(visual))
            return true;
    }
    return false;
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
 * A visual without spans draws whole, as in the visible frame.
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
        total += slots[i].visual->draw_span_count > 0 ? slots[i].visual->draw_span_count : 1;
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
        if (visual->draw_span_count == 0)
            work[n++] = _scene_ordered_paint_work(slots[i].attach, NULL, slots[i].node_slot, 0);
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
 * @param out_attach optional winning item attachment for data position recovery
 * @param out_result output result
 * @return false on a paint miss, so world content may answer
 */
static bool _paint_decode(
    DvzFigure* figure, const DvzPaintQuerySlot* slots, uint32_t count, uint32_t token,
    DvzQueryResult* out_result, const DvzPanelAttach** out_attach)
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
        if (slot->items)
        {
            if (out_attach != NULL)
                *out_attach = slot->attach;
            // The family decodes its own one-based row identity.
            const uint32_t row = region + 1u;
            DvzSceneQueryDecodeContext decode = {
                .build = &slot->build,
                .plan = &slot->plan,
                .bytes = (const uint8_t*)&row,
                .byte_size = sizeof(row),
            };
            DvzSceneQueryReadoutContext readout = {.build = &slot->build, .plan = &slot->plan};
            if (!slot->ops->decode(&decode, out_result) ||
                (slot->ops->readout != NULL && !slot->ops->readout(&readout, out_result)))
                out_result->status = DVZ_QUERY_STATUS_DECODE_FAILED;
            return true;
        }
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
 * Return whether a visual currently paints something.
 *
 * Hidden, empty, span-disabled and zero-effective-alpha content has no coverage.
 *
 * @param visual attached visual, or NULL
 * @return whether the visible frame draws it
 */
static bool _paint_visible(const DvzVisual* visual)
{
    return visual != NULL && _scene_panel_render_visual_is_visible_drawable(visual) &&
           _dvz_scene_query_paint_contributes(visual);
}



/**
 * Select the world attachments that share the painter order of paint on a SOURCE panel.
 *
 * Admit the contiguous topmost group of compatible marker batches. If a batch between
 * explicit paint and an unrelated query contribution could be hidden by that split,
 * report unsupported ordering instead of returning an incorrect item.
 *
 * @param pending pending request
 * @param profile selected profile
 * @param admitted output flag per panel attachment, zero-initialized
 * @return unresolved marker visual, or NULL when ordering is unambiguous
 */
static const DvzVisual*
_paint_admit_source(const DvzPendingQueryRequest* pending, DvzQueryProfile profile, bool* admitted)
{
    const DvzPanel* panel = pending->panel;
    const DvzSceneTargetKind target = pending->request.target;
    if (pending->navigation_depth || profile != DVZ_QUERY_PROFILE_U32_R32 ||
        pending->request.hit_policy != DVZ_QUERY_HIT_FRONTMOST ||
        (target != DVZ_SCENE_TARGET_NONE && target != DVZ_SCENE_TARGET_ITEM &&
         target != DVZ_SCENE_TARGET_OBJECT))
        return NULL;
    uint32_t order[DVZ_SCENE_MAX_VISUALS] = {0};
    _scene_panel_visual_order(panel, order);
    uint32_t first = 0;
    for (; first < panel->visual_count; first++)
    {
        const DvzVisual* visual = panel->visuals[order[first]].visual;
        if (_paint_visible(visual) && visual->paint)
            break;
    }
    if (first == panel->visual_count)
        return NULL;
    const DvzPanelAttach* paint = &panel->visuals[order[first]];
    const DvzFramePlanViewportRect viewport =
        _scene_visual_viewport_rect(panel, paint->visual, paint);
    const uint32_t capability = _dvz_scene_query_target_capability(target);
    bool separate = false;
    for (uint32_t oi = panel->visual_count; oi > first + 1; oi--)
    {
        const DvzPanelAttach* attach = &panel->visuals[order[oi - 1]];
        const DvzVisual* visual = attach->visual;
        if (visual == NULL || visual->paint || !_paint_visible(visual))
            continue;
        if (attach->controller_mode == DVZ_CONTROLLER_FIXED ||
            (visual->query_capabilities & capability) == 0)
            continue;
        const DvzSceneQueryFamilyOps* ops =
            _dvz_scene_query_registry_find_visual_type(visual->type);
        if (!attach->source_paint || ops == NULL || ops->paint_items == NULL ||
            (visual->query_capabilities & DVZ_QUERY_CAPABILITY_ITEM) == 0 ||
            !ops->paint_items(panel, attach))
        {
            separate = true;
            continue;
        }
        if (separate || _scene_visual_viewport_rect(panel, visual, attach) != viewport)
            return visual;
        admitted[order[oi - 1]] = true;
    }
    return NULL;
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
    const bool polar_outside =
        _dvz_scene_query_polar_outside(figure, panel, pending->x, pending->y);
    bool admitted[DVZ_SCENE_MAX_VISUALS] = {0};
    const DvzVisual* unresolved = _paint_admit_source(pending, profile, admitted);
    if (unresolved != NULL)
        return _paint_unsupported(
            figure, unresolved, DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION,
            "cannot compose marker and paint in this source order", out_result);
    uint32_t count = 0;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* attach = &panel->visuals[i];
        DvzVisual* visual = attach->visual;
        if (visual == NULL || (!visual->paint && !admitted[i]) || !_paint_visible(visual))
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
        uint32_t region_count =
            composite != NULL ? _scene_polygon_paint_region_count(composite) : 0;
        const bool items = composite == NULL && ops != NULL && ops->build != NULL &&
                           ops->decode != NULL && ops->paint_items != NULL &&
                           ops->paint_items(panel, attach);
        if (items)
        {
            // Rows left out by the scale stage or the polar clip cover nothing here.
            if (!_dvz_scene_query_attach_draws(panel, visual, attach) ||
                (polar_outside && _dvz_scene_query_attach_polar_clipped(panel, attach)))
                continue;
        }
        else if (
            composite == NULL || ops == NULL || ops->build == NULL || region_count == 0 ||
            visual->draw_span_count != region_count)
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
            .items = items,
            .blocker = (visual->query_capabilities & DVZ_QUERY_CAPABILITY_ITEM) == 0,
            .region_count = region_count,
            .viewport_rect = _scene_visual_viewport_rect(panel, visual, attach),
            .clip_rect = _scene_visual_clip_rect(panel, visual, attach),
        };
    }
    *out_count = count;
    return false;
}



/**
 * Resolve the shared viewport of the selected paint and drop roles clipped at the request.
 *
 * Paint renders in its attachment viewport (the plot rectangle for data and view coordinates)
 * and is scissored to its clip rectangle; the query reproduces both.
 *
 * @param pass selected pass
 * @param panel_ndc request in panel NDC
 * @param out_result terminal result for mixed viewports
 * @return DECLINED when no role covers the request, ANSWERED, or READY
 */
static DvzSceneQueryIdentityStep _paint_frame(
    DvzSceneQueryPaintPass* pass, const vec2 panel_ndc, DvzQueryResult* out_result)
{
    const DvzPanel* panel = pass->pending.panel;
    DvzPaintQuerySlot* slots = pass->slots;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < pass->count; i++)
    {
        DvzPanelDesc clip = {0};
        vec2 ndc = {0};
        if (!_scene_query_frame_rect(
                pass->figure, panel, slots[i].clip_rect == DVZ_FRAME_PLAN_CLIP_RECT_PLOT, &clip) ||
            !_scene_query_rect_ndc(pass->figure, panel, clip, panel_ndc, ndc))
            continue;
        slots[kept++] = slots[i];
    }
    pass->count = kept;
    if (kept == 0)
        return DVZ_SCENE_QUERY_IDENTITY_DECLINED;
    const DvzFramePlanViewportRect viewport = slots[0].viewport_rect;
    for (uint32_t i = 0; i < kept; i++)
    {
        if (slots[i].viewport_rect != viewport ||
            (viewport != DVZ_FRAME_PLAN_VIEWPORT_PLOT && viewport != DVZ_FRAME_PLAN_VIEWPORT_PANEL))
        {
            _paint_unsupported(
                pass->figure, slots[i].visual, DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY,
                "paint roles with different viewports are not composed", out_result);
            return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
        }
    }
    DvzPanelDesc rect = {0};
    if (!_scene_query_frame_rect(
            pass->figure, panel, viewport == DVZ_FRAME_PLAN_VIEWPORT_PLOT, &rect))
        return DVZ_SCENE_QUERY_IDENTITY_DECLINED;
    (void)_scene_query_rect_ndc(pass->figure, panel, rect, panel_ndc, pass->request_ndc);
    // Use the original panel-local pointer rather than round-tripping it through float NDC.
    pass->sample_px[0] = (float)(pass->pending.x + (double)panel->desc.x * pass->figure->width - rect.x);
    pass->sample_px[1] = (float)(pass->pending.y + (double)panel->desc.y * pass->figure->height - rect.y);
    pass->target_width = (uint32_t)rect.width;
    pass->target_height = (uint32_t)rect.height;
    return DVZ_SCENE_QUERY_IDENTITY_READY;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Select the paint covering one request.
 *
 * @param figure parent figure
 * @param pending pending request, copied into the pass
 * @param profile selected query profile
 * @param panel_ndc request position in panel NDC
 * @param out_result terminal result when the selection answers
 * @param out_pass pass receiving the selected roles
 * @return DECLINED when no paint can cover the request, ANSWERED, or READY to build
 */
DvzSceneQueryIdentityStep _dvz_scene_query_paint_select(
    DvzFigure* figure, const DvzPendingQueryRequest* pending, DvzQueryProfile profile,
    const vec2 panel_ndc, DvzQueryResult* out_result, DvzSceneQueryPaintPass* out_pass)
{
    ANN(figure);
    ANN(pending);
    ANN(pending->panel);
    ANN(panel_ndc);
    ANN(out_result);
    ANN(out_pass);
    *out_pass = (DvzSceneQueryPaintPass){0};
    const DvzPanel* panel = pending->panel;

    bool has_paint = false;
    for (uint32_t i = 0; i < panel->visual_count && !has_paint; i++)
        has_paint = panel->visuals[i].visual != NULL && panel->visuals[i].visual->paint;
    if (!has_paint)
        return DVZ_SCENE_QUERY_IDENTITY_DECLINED;

    // Answer the current semantic state: realize pending polygon edits, as the next frame will.
    _scene_prepare_composite_visuals(figure);

    DvzPaintQuerySlot* slots = NULL;
    if (!_dvz_scene_query_alloc(
            "paint", (void**)&slots, panel->visual_count, sizeof(DvzPaintQuerySlot)))
    {
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    uint32_t count = 0;
    if (_paint_collect(figure, pending, profile, slots, &count, out_result))
    {
        dvz_free(slots);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    if (count == 0)
    {
        dvz_free(slots);
        return DVZ_SCENE_QUERY_IDENTITY_DECLINED;
    }
    *out_pass = (DvzSceneQueryPaintPass){
        .figure = figure,
        .pending = *pending,
        .profile = profile,
        .slots = slots,
        .count = count,
    };
    DvzSceneQueryIdentityStep step = _paint_frame(out_pass, panel_ndc, out_result);
    if (step != DVZ_SCENE_QUERY_IDENTITY_READY)
        _dvz_scene_query_paint_pass_destroy(out_pass);
    return step;
}



/**
 * Build the ordered paint plan of a selected pass.
 *
 * On ANSWERED the pass is destroyed. On READY `pass->plan` holds one render node, one identity
 * target and the readback of its one-texel payload.
 *
 * @param pass selected pass
 * @param executor request executor providing timing counters
 * @param caps capability snapshot used by family builds
 * @param layouts request-scoped panel layouts, borrowed for this call only
 * @param out_result terminal result when the build ends the request
 * @return ANSWERED or READY
 */
DvzSceneQueryIdentityStep _dvz_scene_query_paint_build(
    DvzSceneQueryPaintPass* pass, DvzSceneRequestExecutor* executor,
    const DvzCapabilitySnapshot* caps, DvzPathEnvelopeLayoutScope* layouts,
    DvzQueryResult* out_result)
{
    ANN(pass);
    ANN(pass->figure);
    ANN(pass->slots);
    ANN(executor);
    ANN(caps);
    ANN(out_result);
    DvzFigure* figure = pass->figure;
    const DvzPendingQueryRequest* pending = &pass->pending;
    DvzPaintQuerySlot* slots = pass->slots;
    const uint32_t count = pass->count;
    DvzFramePlan* plan = dvz_frame_plan("figure.query.paint", pending->request.request_id);
    if (plan == NULL)
    {
        _dvz_scene_query_paint_pass_destroy(pass);
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    pass->plan = plan;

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
            .blocker = slot->items && slot->blocker,
            .metadata = &slot->metadata,
        };
        dvz_snprintf(slot->identity.prefix, sizeof(slot->identity.prefix), "p%u_paint", i);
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
        slot->build.request_ndc[0] = pass->request_ndc[0];
        slot->build.request_ndc[1] = pass->request_ndc[1];
        // A recentered projection changes rounding at the exact edge of an antialiased
        // stroke. Evaluate coverage in the original viewport and move only the raster proxy.
        if (slot->stroke && _scene_screen_scale(figure) == _scene_scale_or_one(figure->user_scale) &&
            _scene_panel_attachment_mvp(
                pending->panel, slot->visual, slot->attach, NULL, &slot->build.pixel_mvp))
        {
            slot->build.physical_pixel_frame = true;
            slot->build.pixel_mvp.flags =
                (slot->build.pixel_mvp.flags & DVZ_SCENE_QUERY_TOKEN_FLAGS_MASK) |
                DVZ_SCENE_QUERY_PIXEL_FRAME_BIT;
            glm_vec4_copy(
                ((vec4){pass->sample_px[0], pass->sample_px[1], (float)pass->target_width,
                        (float)pass->target_height}),
                slot->build.pixel_frame);
        }
        bool built = slot->ops->build(&slot->build, &slot->plan) && slot->identity.contributed &&
                     !slot->identity.overflow &&
                     (slot->items || (_paint_rewrite_tokens(slot) &&
                                      (slot->stroke || _paint_fill_index(slot, plan))));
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
    for (uint32_t i = 0; i < count; i++)
        slots[i].build.layouts = NULL;
    if (executor->timing_enabled)
        executor->last_timing.build_ns += dvz_time_monotonic_ns() - phase_start;
    if (failure != DVZ_QUERY_STATUS_UNKNOWN)
    {
        _paint_unsupported(
            figure, failed_visual, failure, "a paint role could not build its query contribution",
            out_result);
        _dvz_scene_query_paint_pass_destroy(pass);
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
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
                plan, pending->panel, slots[i].visual, slots[i].attach, slots[i].node_slot,
                pass->request_ndc, false, pass->target_width, pass->target_height, 0);
        if (ok && slots[i].identity.physical_pixel_frame)
        {
            DvzFramePlanNode* render = dvz_frame_plan_last_render_node(plan);
            render->u.render.visual_mvp[slots[i].node_slot] = slots[i].identity.pixel_mvp;
        }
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
        _dvz_scene_query_paint_pass_destroy(pass);
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    }
    return DVZ_SCENE_QUERY_IDENTITY_READY;
}



/**
 * Decode the read-back token of a built pass, then destroy the pass.
 *
 * @param pass built pass
 * @param token read-back token
 * @param out_attach optional winning item attachment for data position recovery
 * @param out_result output result
 * @return false on a paint miss, so world content must answer
 */
bool _dvz_scene_query_paint_finish(
    DvzSceneQueryPaintPass* pass, uint32_t token, DvzQueryResult* out_result,
    const DvzPanelAttach** out_attach)
{
    ANN(pass);
    ANN(out_result);
    bool answered =
        _paint_decode(pass->figure, pass->slots, pass->count, token, out_result, out_attach);
    _dvz_scene_query_paint_pass_destroy(pass);
    return answered;
}



/**
 * Release the plan and per-role storage of a paint pass.
 *
 * @param pass pass, reset to empty
 */
void _dvz_scene_query_paint_pass_destroy(DvzSceneQueryPaintPass* pass)
{
    if (pass == NULL)
        return;
    if (pass->plan != NULL)
        dvz_frame_plan_destroy(pass->plan);
    _paint_slots_destroy(pass->slots, pass->count);
    *pass = (DvzSceneQueryPaintPass){0};
}



/**
 * Answer a request from the ordered paint of its panel with the native runtime.
 *
 * @param figure parent figure
 * @param runtime native DRP2 runtime
 * @param executor request executor owning retained query objects
 * @param caps capability snapshot
 * @param pending pending request
 * @param request_ndc request position in panel NDC
 * @param profile selected query profile
 * @param layouts request-scoped panel layouts
 * @param out_attach optional winning item attachment for data position recovery
 * @param out_result output result
 * @return false when no paint covers the request, so world content must answer
 */
bool _dvz_scene_query_paint_process(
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

    DvzSceneQueryPaintPass pass = {0};
    DvzSceneQueryIdentityStep step =
        _dvz_scene_query_paint_select(figure, pending, profile, request_ndc, out_result, &pass);
    if (step != DVZ_SCENE_QUERY_IDENTITY_READY)
        return step == DVZ_SCENE_QUERY_IDENTITY_ANSWERED;
    if (runtime == NULL)
    {
        const DvzVisual* first = ((DvzPaintQuerySlot*)pass.slots)[0].visual;
        _dvz_scene_query_paint_pass_destroy(&pass);
        return _paint_unsupported(
            figure, first, DVZ_QUERY_STATUS_GPU_EXEC_FAILED,
            "paint queries require a GPU runtime", out_result);
    }
    step = _dvz_scene_query_paint_build(&pass, executor, caps, layouts, out_result);
    if (step != DVZ_SCENE_QUERY_IDENTITY_READY)
        return true;

    /* Retained DRP2 objects of another plan shape or payload are rebuilt for this pass. */
    if (!executor->active_query_composed || executor->active_query_profile != profile)
        _scene_request_executor_destroy(executor);
    if (!_scene_request_executor_prepare(executor, runtime))
    {
        _dvz_scene_query_paint_pass_destroy(&pass);
        out_result->status = DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        return true;
    }
    executor->active_query_composed = true;
    executor->active_query_family = DVZ_SCENE_VISUAL_FAMILY_NONE;
    executor->active_query_target = pending->request.target;
    executor->active_query_profile = profile;

    uint32_t token = 0;
    bool executed = false;
    bool ok = _dvz_scene_query_execute_readback(
        figure->scene, executor, caps, pass.plan, pass.target_width, pass.target_height,
        DVZ_FORMAT_R32_UINT, (uint8_t*)&token, sizeof(token), &executed);
    if (!ok)
    {
        out_result->status =
            executed ? DVZ_QUERY_STATUS_READBACK_FAILED : DVZ_QUERY_STATUS_GPU_EXEC_FAILED;
        _dvz_scene_query_paint_pass_destroy(&pass);
        return true;
    }
    uint64_t phase_start = executor->timing_enabled ? dvz_time_monotonic_ns() : 0;
    bool answered = _dvz_scene_query_paint_finish(&pass, token, out_result, out_attach);
    if (executor->timing_enabled)
        executor->last_timing.decode_ns += dvz_time_monotonic_ns() - phase_start;
    return answered;
}
