/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene query scratch storage                                                                  */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_overflow.h"
#include "core/axis_scale_internal.h"
#include "datoviz/math/_cglm.h"
#include "internal.h"
#include "scene_emit/scale_stage.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Resolve a qualified Cartesian attachment and its original physical raster sample.
 *
 * Retain the original matrices and supporting-line arithmetic. Only the query raster proxy
 * moves to its first pixel; coverage evaluates the original selected physical sample.
 * The ordinary attachment inverse still receives the unchanged request.
 *
 * @param ctx current query build context
 * @param out original attachment MVP and private query flag, unchanged when unavailable
 * @param pixel_frame original local physical sample xy and viewport extent zw
 * @return true for a finite, axis-aligned affine DATA attachment on a committed target
 */
bool _dvz_scene_query_pixel_mvp(
    const DvzSceneQueryBuildContext* ctx, DvzMVP* out, vec4 pixel_frame)
{
    ANN(ctx);
    ANN(ctx->pending);
    ANN(pixel_frame);
    const DvzPanel* panel = ctx->panel;
    const DvzFigure* figure = ctx->figure;
    const DvzPanelAttach* attach = _scene_query_resolve_attach(panel, ctx->visual, ctx->attach);
    if (out == NULL || attach == NULL || attach->coord_space != DVZ_VISUAL_COORD_DATA ||
        attach->controller_mode == DVZ_CONTROLLER_FIXED || panel->camera != NULL ||
        panel->arcball != NULL || panel->coord_transform.kind != DVZ_COORD_TRANSFORM_NONE ||
        _panel_axis_scale_at(panel, DVZ_DIM_X, attach->domain_x) != NULL ||
        _panel_axis_scale_at(panel, DVZ_DIM_Y, attach->domain_y) != NULL || figure->width == 0 ||
        figure->height == 0 || figure->committed_target_width == 0 ||
        figure->committed_target_height == 0)
        return false;
    DvzMVP original = {0};
    if (!_scene_panel_attachment_mvp(panel, ctx->visual, attach, NULL, &original))
        return false;
    mat4 pv = {0}, full = {0};
    glm_mat4_mul(original.proj, original.view, pv);
    glm_mat4_mul(pv, original.model, full);
    for (uint32_t j = 0; j < 4; j++)
        for (uint32_t k = 0; k < 4; k++)
            if (!isfinite(full[j][k]))
                return false;
    // Perspective, rotated screen axes and unqualified placement keep their existing route.
    if (full[0][3] != 0 || full[1][3] != 0 || full[2][3] != 0 || !(full[3][3] > 0) ||
        full[0][1] != 0 || full[1][0] != 0)
        return false;
    double viewport[4] = {0};
    if (!_scene_query_attach_drawn_viewport(panel, ctx->visual, attach, viewport))
        return false;
    double sx = (double)figure->committed_target_width / figure->width;
    double sy = (double)figure->committed_target_height / figure->height;
    double px = (panel->desc.x * (double)figure->width + ctx->pending->x) * sx;
    double py = (panel->desc.y * (double)figure->height + ctx->pending->y) * sy;
    if (!isfinite(px) || !isfinite(py) || px < 0 || py < 0 ||
        px >= figure->committed_target_width || py >= figure->committed_target_height)
        return false;
    px = floor(px);
    py = floor(py);
    DvzMVP result = original;
    // Match the fragment's original F32 framebuffer-position minus viewport-origin sequence.
    vec4 frame = {
        (float)(px + .5) - (float)(viewport[0] * sx), (float)(py + .5) - (float)(viewport[1] * sy),
        (float)(viewport[2] * sx), (float)(viewport[3] * sy)};
    for (uint32_t j = 0; j < 4; j++)
        if (!isfinite(frame[j]))
            return false;
    result.flags =
        (original.flags & DVZ_SCENE_QUERY_TOKEN_FLAGS_MASK) | DVZ_SCENE_QUERY_PIXEL_FRAME_BIT;
    *out = result;
    glm_vec4_copy(frame, pixel_frame);
    return true;
}


/**
 * Shift an MVP so a request NDC coordinate lands on the readback target NDC.
 *
 * @param mvp the MVP to update
 * @param delta request-target delta in query NDC coordinates
 */
static void _query_recenter_mvp(DvzMVP* mvp, const vec2 delta)
{
    ANN(mvp);
    ANN(delta);
    for (uint32_t col = 0; col < 4; col++)
    {
        mvp->proj[col][0] -= delta[0] * mvp->proj[col][3];
        mvp->proj[col][1] -= delta[1] * mvp->proj[col][3];
    }
}



/**
 * Destroy a synthetic query frame plan wrapper.
 *
 * @param plan the plan wrapper
 */
void _scene_query_scratch_destroy(DvzSceneQueryScratch* plan)
{
    if (plan == NULL)
        return;
    dvz_frame_plan_destroy(plan->plan);
    plan->plan = NULL;
    dvz_free(plan->query_positions);
    plan->query_positions = NULL;
    dvz_free(plan->query_fragment_clip);
    plan->query_fragment_clip = NULL;
    dvz_free(plan->query_texcoords);
    plan->query_texcoords = NULL;
    dvz_free(plan->query_colors);
    plan->query_colors = NULL;
    dvz_free(plan->query_identity);
    plan->query_identity = NULL;
    dvz_free(plan->query_size);
    plan->query_size = NULL;
    dvz_free(plan->query_alpha);
    plan->query_alpha = NULL;
    dvz_free(plan->query_ids);
    plan->query_ids = NULL;
    dvz_free(plan->query_position_start);
    plan->query_position_start = NULL;
    dvz_free(plan->query_position_curr);
    plan->query_position_curr = NULL;
    dvz_free(plan->query_position_end);
    plan->query_position_end = NULL;
    dvz_free(plan->query_position_next);
    plan->query_position_next = NULL;
    dvz_free(plan->query_line_width);
    plan->query_line_width = NULL;
    dvz_free(plan->query_path_flags);
    plan->query_path_flags = NULL;
    dvz_free(plan->query_path_distance);
    plan->query_path_distance = NULL;
    dvz_free(plan->query_indices);
    plan->query_indices = NULL;
    for (uint32_t i = 0; i < plan->query_scaled_count; i++)
    {
        dvz_free(plan->query_scaled[i]);
        plan->query_scaled[i] = NULL;
    }
    plan->query_scaled_count = 0;
}






/**
 * Return whether a visual draws scaled geometry in a panel (DATA attachment, nonlinear axis).
 *
 * @param panel the panel
 * @param visual the visual
 * @param attach the queried attachment, or NULL for the visual's first
 * @return whether its query geometry must be scaled like its draw
 */
bool _scene_query_attach_scaled(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach)
{
    const DvzPanelAttach* resolved = _scene_query_resolve_attach(panel, visual, attach);
    return resolved != NULL && _attach_scaled(panel, resolved);
}



/**
 * Return the position rows a query uploads: the retained rows, or their scaled copy.
 *
 * The scaled copy is f(local * p) per axis, as drawn by the attachment, and is owned by the
 * scratch. Item ids and retained values are unchanged, so readouts report source values.
 *
 * @param panel the panel
 * @param visual the visual
 * @param attach the queried attachment, or NULL for the visual's first
 * @param scratch the query scratch owning the copy
 * @param rows the retained rows
 * @param count row count
 * @param item_size bytes per row: 8 (vec2) or 12 (vec3)
 * @return the rows to upload, or NULL on allocation failure
 */
const void* _scene_query_scaled_positions(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach,
    DvzSceneQueryScratch* scratch, const void* rows, uint64_t count, uint32_t item_size)
{
    ANN(scratch);
    if (rows == NULL || !_scene_query_attach_scaled(panel, visual, attach))
        return rows;
    if ((item_size != 2 * sizeof(float) && item_size != 3 * sizeof(float)) ||
        scratch->query_scaled_count >= 4)
        return NULL;
    float* scaled = _scene_scale_stage_positions(
        panel, _scene_query_resolve_attach(panel, visual, attach), visual, (const float*)rows,
        count,
        item_size / (uint32_t)sizeof(float));
    if (scaled == NULL)
        return NULL;
    scratch->query_scaled[scratch->query_scaled_count++] = scaled;
    return scaled;
}



/**
 * Scale query geometry rows in place when the attachment draws scaled geometry.
 *
 * @param panel the panel
 * @param visual the visual
 * @param attach the queried attachment, or NULL for the visual's first
 * @param rows query-owned rows
 * @param count row count
 * @param components floats per row, 2 or 3
 * @return false on allocation failure
 */
bool _scene_query_scale_inplace(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach, float* rows,
    uint64_t count, uint32_t components)
{
    if (rows == NULL || count == 0 || !_scene_query_attach_scaled(panel, visual, attach))
        return true;
    float* scaled = _scene_scale_stage_positions(
        panel, _scene_query_resolve_attach(panel, visual, attach), visual, rows, count,
        components);
    if (scaled == NULL)
        return false;
    dvz_memcpy(
        rows, count * components * sizeof(float), scaled, count * components * sizeof(float));
    dvz_free(scaled);
    return true;
}



/**
 * Allocate a temporary query buffer with checked size arithmetic.
 *
 * @param label diagnostic query family label
 * @param out_ptr output pointer
 * @param count item count
 * @param item_size item byte size
 * @return true when allocation succeeds
 */
bool _dvz_scene_query_alloc(
    const char* label, void** out_ptr, uint64_t count, uint64_t item_size)
{
    ANN(label);
    ANN(out_ptr);
    uint64_t bytes = 0;
    if (_dvz_mul_u64_overflows(count, item_size, &bytes) || bytes > SIZE_MAX)
    {
        log_error("%s query request buffer size overflow", label);
        return false;
    }
    void* ptr = dvz_calloc((size_t)count, (size_t)item_size);
    if (ptr == NULL && bytes > 0)
    {
        log_error("%s query request buffer allocation failed", label);
        return false;
    }
    *out_ptr = ptr;
    return true;
}



/**
 * Return the offscreen query target extent for one panel.
 *
 * @param figure parent figure
 * @param panel panel receiving the query
 * @param out_target_width output target width
 * @param out_target_height output target height
 * @return true when the extent is valid
 */
bool _dvz_scene_query_target_extent(
    const DvzFigure* figure, const DvzPanel* panel, uint32_t* out_target_width,
    uint32_t* out_target_height)
{
    ANN(figure);
    ANN(panel);
    ANN(out_target_width);
    ANN(out_target_height);
    double panel_width = panel->desc.width * (double)figure->width;
    double panel_height = panel->desc.height * (double)figure->height;
    if (panel_width <= 0.0 || panel_height <= 0.0)
        return false;
    uint32_t target_width = (uint32_t)(panel_width + 0.5);
    uint32_t target_height = (uint32_t)(panel_height + 0.5);
    *out_target_width = target_width == 0 ? 1 : target_width;
    *out_target_height = target_height == 0 ? 1 : target_height;
    return true;
}



/**
 * Resolve the request-centred MVP of one visual attachment.
 *
 * @param panel panel receiving the query
 * @param visual attached visual, or NULL for the panel MVP
 * @param routed the queried attachment, or NULL for the visual's first
 * @param request_ndc request coordinate in the target frame NDC
 * @param panel_frame whether the target frame is the panel rather than the visual's viewport
 * @param target_width offscreen target width
 * @param target_height offscreen target height
 * @param token_flags identity token bits stored above the MVP flag mask
 * @param out output MVP
 */
static void _query_request_mvp(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* routed,
    const vec2 request_ndc, bool panel_frame,
    uint32_t target_width, uint32_t target_height, uint32_t token_flags, DvzMVP* out)
{
    ANN(panel);
    ANN(request_ndc);
    ANN(out);
    const DvzPanelAttach* attach = _scene_query_resolve_attach(panel, visual, routed);
    DvzMVP mvp = {0};
    if (attach == NULL || !_scene_panel_attachment_mvp(panel, visual, attach, NULL, &mvp))
        _scene_panel_apply_mvp(panel, &mvp);
    if (panel_frame)
        _scene_query_attachment_frame(panel, visual, attach, request_ndc, &mvp);
    vec2 target_ndc = {
        -1.0f + 1.0f / (float)target_width,
        1.0f - 1.0f / (float)target_height,
    };
    vec2 delta = {request_ndc[0] - target_ndc[0], request_ndc[1] - target_ndc[1]};
    _query_recenter_mvp(&mvp, delta);
    mvp.flags = (mvp.flags & DVZ_SCENE_QUERY_TOKEN_FLAGS_MASK) | token_flags;
    *out = mvp;
}



/**
 * Apply the request-centered MVP and viewport, optionally skipping the attachment frame.
 *
 * @param plan frame plan
 * @param panel panel receiving the query
 * @param visual queried visual, or NULL for the panel MVP
 * @param attach the queried attachment, or NULL for the visual's first
 * @param request_ndc request coordinate in panel-local NDC
 * @param panel_frame whether to map the attachment viewport and clip into the panel frame
 * @param target_width offscreen target width
 * @param target_height offscreen target height
 */
static void _query_apply_render_state(
    DvzFramePlan* plan, const DvzPanel* panel, const DvzVisual* visual,
    const DvzPanelAttach* attach, const vec2 request_ndc, bool panel_frame,
    uint32_t target_width, uint32_t target_height)
{
    ANN(plan);
    ANN(panel);
    ANN(request_ndc);
    DvzFramePlanNode* render = dvz_frame_plan_last_render_node(plan);
    if (render == NULL || render->u.render.visual_count == 0)
        return;

    DvzMVP mvp = {0};
    _query_request_mvp(
        panel, visual, attach, request_ndc, panel_frame, target_width, target_height, 0, &mvp);
    render->u.render.has_mvp = true;
    render->u.render.apply_mvp = mvp;
    render->u.render.has_viewport = true;
    render->u.render.viewport =
        (DvzSceneViewportUniform){0.0f, 0.0f, (float)target_width, (float)target_height};
    render->u.render.controller_modes[0] = DVZ_CONTROLLER_APPLY;
}



/**
 * Apply the request-centered MVP and viewport to a query render node.
 *
 * @param plan frame plan
 * @param panel panel receiving the query
 * @param visual queried visual, or NULL for the panel MVP
 * @param attach the queried attachment, or NULL for the visual's first
 * @param request_ndc request coordinate in panel-local NDC
 * @param target_width offscreen target width
 * @param target_height offscreen target height
 */
void _dvz_scene_query_apply_render_state(
    DvzFramePlan* plan, const DvzPanel* panel, const DvzVisual* visual,
    const DvzPanelAttach* attach, const vec2 request_ndc, uint32_t target_width,
    uint32_t target_height)
{
    _query_apply_render_state(
        plan, panel, visual, attach, request_ndc, true, target_width, target_height);
}



/**
 * Apply one visual's request-centred MVP and identity token bits inside a shared identity node.
 *
 * @param plan frame plan whose last node is the identity render node
 * @param panel panel receiving the query
 * @param visual contributing visual
 * @param attach the contributing attachment, or NULL for the visual's first
 * @param slot render-node visual slot of the contribution
 * @param request_ndc request coordinate in the target frame NDC
 * @param panel_frame whether the target is panel-sized (true) or already the visual's viewport
 * @param target_width offscreen target width
 * @param target_height offscreen target height
 * @param token_flags identity token bits for draw-index families, zero otherwise
 */
void _dvz_scene_query_apply_identity_state(
    DvzFramePlan* plan, const DvzPanel* panel, const DvzVisual* visual,
    const DvzPanelAttach* attach, uint32_t slot, const vec2 request_ndc, bool panel_frame,
    uint32_t target_width, uint32_t target_height,
    uint32_t token_flags)
{
    ANN(plan);
    ANN(panel);
    ANN(visual);
    ANN(request_ndc);
    DvzFramePlanNode* render = dvz_frame_plan_last_render_node(plan);
    if (render == NULL || slot >= render->u.render.visual_count)
        return;

    DvzMVP panel_mvp = {0};
    _query_request_mvp(
        panel, NULL, NULL, request_ndc, panel_frame, target_width, target_height, 0, &panel_mvp);
    DvzMVP mvp = {0};
    _query_request_mvp(
        panel, visual, attach, request_ndc, panel_frame, target_width, target_height,
        token_flags, &mvp);
    render->u.render.has_mvp = true;
    render->u.render.apply_mvp = panel_mvp;
    render->u.render.has_viewport = true;
    render->u.render.viewport =
        (DvzSceneViewportUniform){0.0f, 0.0f, (float)target_width, (float)target_height};
    render->u.render.controller_modes[slot] = DVZ_CONTROLLER_APPLY;
    render->u.render.visual_mvp[slot] = mvp;
    render->u.render.visual_has_mvp[slot] = true;
}



/**
 * Return whether a family build owns its frame plan rather than contributing to a shared one.
 *
 * @param ctx build context
 * @return true outside identity passes
 */
bool _dvz_scene_query_plan_owned(const DvzSceneQueryBuildContext* ctx)
{
    ANN(ctx);
    return ctx->identity == NULL;
}



/**
 * Write the query resource id for one family resource suffix.
 *
 * Standalone family plans keep the historical `query0_` prefix. Identity contributions use the
 * per-slot prefix so several visuals can share one plan and render node.
 *
 * @param ctx build context
 * @param suffix resource suffix such as `position`
 * @param out output buffer
 * @param out_size output buffer size
 */
void _dvz_scene_query_resource_id(
    const DvzSceneQueryBuildContext* ctx, const char* suffix, char* out, size_t out_size)
{
    ANN(ctx);
    ANN(suffix);
    ANN(out);
    if (ctx->identity == NULL)
        dvz_snprintf(out, out_size, "query0_%s", suffix);
    else
        dvz_snprintf(out, out_size, "%s_%s", ctx->identity->prefix, suffix);
}



/**
 * Return the plan receiving a family's query uploads.
 *
 * @param ctx build context
 * @param plan_id standalone plan id
 * @return a new owned plan, or the borrowed shared identity plan
 */
DvzFramePlan* _dvz_scene_query_plan_open(
    const DvzSceneQueryBuildContext* ctx, const char* plan_id)
{
    ANN(ctx);
    ANN(plan_id);
    ANN(ctx->pending);
    if (ctx->identity != NULL)
        return ctx->identity->plan;
    return dvz_frame_plan(plan_id, ctx->pending->request.request_id);
}



/**
 * Append the one-texel r32uint copy and readback used by every u32 query plan.
 *
 * @param plan frame plan
 * @param request_id query request id
 * @return true when both nodes were appended
 */
bool _dvz_scene_query_plan_append_readback(DvzFramePlan* plan, uint64_t request_id)
{
    return _dvz_scene_query_plan_append_readback_format(plan, request_id, DVZ_FORMAT_R32_UINT);
}



/**
 * Append the one-texel copy and readback of an identity or identity/depth target.
 *
 * @param plan frame plan
 * @param request_id readback correlation identity
 * @param format DVZ_FORMAT_R32_UINT identity or DVZ_FORMAT_R32G32_UINT identity/depth pair
 * @return whether the copy and readback were appended
 */
bool _dvz_scene_query_plan_append_readback_format(
    DvzFramePlan* plan, uint64_t request_id, uint32_t format)
{
    ANN(plan);
    const uint32_t payload_size =
        format == DVZ_FORMAT_R32G32_UINT ? 2 * sizeof(uint32_t) : sizeof(uint32_t);
    DvzFramePlanCopyDesc copy = dvz_frame_plan_copy_desc();
    copy.src_resource_id = "target.query";
    copy.dst_resource_id = "buf.query";
    copy.extent[0] = 1;
    copy.extent[1] = 1;
    copy.extent[2] = 1;
    copy.format = format;
    copy.bytes_per_texel = payload_size;
    copy.bytes_per_row = payload_size;
    copy.rows_per_image = 1;
    copy.byte_size = payload_size;
    copy.request_id = request_id;
    return dvz_frame_plan_copy_ex(plan, &copy) &&
           dvz_frame_plan_readback(plan, "buf.query", "request.query");
}



/**
 * Finish one family query plan.
 *
 * A standalone plan receives its render node, request-centred state, copy and readback. An
 * identity contribution only returns its render metadata; the identity pass owns the node.
 *
 * @param ctx build context
 * @param plan plan returned by `_dvz_scene_query_plan_open()`
 * @param metadata family render metadata
 * @param target_width offscreen target width
 * @param target_height offscreen target height
 * @return true on success
 */
bool _dvz_scene_query_plan_close(
    const DvzSceneQueryBuildContext* ctx, DvzFramePlan* plan,
    const DvzFramePlanVisualMeta* metadata, uint32_t target_width, uint32_t target_height)
{
    return _dvz_scene_query_plan_close_format(
        ctx, plan, metadata, target_width, target_height, DVZ_FORMAT_R32_UINT);
}



/**
 * Finish one family query plan with an explicit readback payload format.
 *
 * Inside an identity pass the pass owns the render node and readback, so the format only
 * matters for standalone plans.
 *
 * @param ctx build context
 * @param plan plan returned by _dvz_scene_query_plan_open()
 * @param metadata render metadata of the family draw
 * @param target_width query target width
 * @param target_height query target height
 * @param format readback payload format
 * @return whether the plan was finished
 */
bool _dvz_scene_query_plan_close_format(
    const DvzSceneQueryBuildContext* ctx, DvzFramePlan* plan,
    const DvzFramePlanVisualMeta* metadata, uint32_t target_width, uint32_t target_height,
    uint32_t format)
{
    return _dvz_scene_query_plan_close_frame(
        ctx, plan, metadata, target_width, target_height, format, true);
}



/**
 * Finish one family query plan, choosing whether the attachment frame maps its geometry.
 *
 * Families whose geometry is already expressed in the panel query frame (path envelope
 * blockers remap their endpoints from the drawn viewport) pass `panel_frame = false` so the
 * attachment viewport and clip are not applied twice. In an identity pass the identity build
 * applies the per-slot render state instead.
 *
 * @param ctx build context
 * @param plan plan returned by _dvz_scene_query_plan_open()
 * @param metadata render metadata of the family draw
 * @param target_width query target width
 * @param target_height query target height
 * @param format readback payload format
 * @param panel_frame whether to map the attachment viewport and clip into the panel frame
 * @return whether the plan was finished
 */
bool _dvz_scene_query_plan_close_frame(
    const DvzSceneQueryBuildContext* ctx, DvzFramePlan* plan,
    const DvzFramePlanVisualMeta* metadata, uint32_t target_width, uint32_t target_height,
    uint32_t format, bool panel_frame)
{
    ANN(ctx);
    ANN(metadata);
    if (plan == NULL)
        return false;
    if (ctx->identity != NULL)
    {
        ANN(ctx->identity->metadata);
        *ctx->identity->metadata = *metadata;
        ctx->identity->metadata->has_metadata = true;
        ctx->identity->contributed = true;
        ctx->identity->physical_pixel_frame = ctx->physical_pixel_frame;
        if (ctx->physical_pixel_frame)
            ctx->identity->pixel_mvp = ctx->pixel_mvp;
        return true;
    }
    bool ok = dvz_frame_plan_render_panel(
                  plan, "panel.query", "target.query", true,
                  (DvzPanelDesc){.x = 0, .y = 0, .width = 1, .height = 1}) &&
              dvz_frame_plan_render_visual(plan, "query0") &&
              dvz_frame_plan_render_visual_metadata(plan, metadata);
    if (ok)
    {
        _query_apply_render_state(
            plan, ctx->panel, ctx->visual, ctx->attach, ctx->request_ndc, panel_frame,
            target_width, target_height);
        if (ctx->physical_pixel_frame)
        {
            DvzFramePlanNode* render = dvz_frame_plan_last_render_node(plan);
            render->u.render.apply_mvp = ctx->pixel_mvp;
        }
    }
    return ok && _dvz_scene_query_plan_append_readback_format(
                     plan, ctx->pending->request.request_id, format);
}



/**
 * Match a native identity slot and restore its range of encoded tokens on a hit.
 * The caller supplies all revisions that affect the uploaded rows. A miss records the
 * same key for publication after successful execution.
 *
 * @param ctx identity contribution
 * @param plan plan with static geometry keys
 * @return whether the retained buffers match
 */
bool _dvz_scene_query_reuse_geometry(const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* plan)
{
    DvzSceneQueryIdentity* identity = ctx->identity;
    const DvzQueryGeometrySlot* entry = identity->retained_geometry;
    plan->static_cache_key_count = DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT;
    if (entry->visual_id != ctx->visual->id || entry->target != ctx->pending->request.target ||
        entry->token_base != identity->token_base || entry->blocker != identity->blocker)
        return false;
    for (uint32_t k = 0; k < DVZ_SCENE_QUERY_STATIC_CACHE_KEY_COUNT; k++)
        if (entry->versions[k] != plan->static_cache_keys[k])
            return false;
    identity->token_count = entry->token_count;
    return true;
}



/**
 * Reuse authored circular point rows when camera and radius controls are uniform-only.
 *
 * This entry point is opt-in: the producer must not bake view, user scale, size scale or
 * pick-region controls into the cached rows. Other families and stateful/projected rows
 * retain the original revision keys. Result freshness still uses query_input_revision.
 *
 * @param ctx identity contribution using uniform-controlled point radii
 * @param plan plan with authored-geometry versions
 * @return whether the retained buffers match all geometry and identity keys
 */
bool _dvz_scene_query_reuse_point_geometry(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryPlan* plan)
{
    if (ctx == NULL || plan == NULL || ctx->visual == NULL || ctx->panel == NULL ||
        ctx->pending == NULL || ctx->identity == NULL ||
        ctx->identity->retained_geometry == NULL)
        return false;
    const DvzVisual* visual = ctx->visual;
    if (visual->type == DVZ_VISUAL_TYPE_POINT && visual->family_state != NULL &&
        _visual_family_state(visual)->marker_pick.enabled &&
        !visual->material.point_style_enabled && !visual->material.depth_cue_enabled &&
        visual->alpha_mode != DVZ_ALPHA_MASK && !_scene_query_has_item_state(visual) &&
        !_scene_query_attach_scaled(ctx->panel, visual, ctx->attach))
    {
        // Attribute versions, content generation, row count and figure id remain significant.
        plan->static_cache_keys[3] = 0;
        plan->static_cache_keys[7] = 0;
    }
    return _dvz_scene_query_reuse_geometry(ctx, plan);
}



/**
 * Encode explicit one-based family IDs as identity-pass tokens in place.
 *
 * Zero stays zero (no identity, the query shader discards it). Outside an identity pass the IDs
 * are left unchanged.
 *
 * @param ctx build context
 * @param ids one-based IDs, zero for invalid content
 * @param count ID count
 * @return false when a token would overflow the u32 token range
 */
bool _dvz_scene_query_encode_ids(
    const DvzSceneQueryBuildContext* ctx, uint32_t* ids, uint64_t count)
{
    ANN(ctx);
    DvzSceneQueryIdentity* identity = ctx->identity;
    if (identity == NULL)
        return true;
    if (count > 0)
        ANN(ids);
    uint64_t max_id = 0;
    for (uint64_t i = 0; i < count; i++)
        max_id = ids[i] > max_id ? ids[i] : max_id;
    uint64_t token_count = identity->blocker ? (max_id > 0 ? 1u : 0u) : max_id;
    if (identity->token_base == 0 ||
        (token_count > 0 && (uint64_t)identity->token_base + token_count - 1u > UINT32_MAX))
    {
        identity->overflow = true;
        return false;
    }
    for (uint64_t i = 0; i < count; i++)
    {
        if (ids[i] == 0)
            continue;
        ids[i] = identity->blocker ? identity->token_base : identity->token_base + ids[i] - 1u;
    }
    identity->token_count = token_count;
    identity->draw_index_tokens = false;
    return true;
}



/**
 * Encode the one-based IDs of explicit identity payloads as identity-pass tokens in place.
 *
 * Same contract as _dvz_scene_query_encode_ids() for families that upload an ID with its
 * effective coverage alpha.
 *
 * @param ctx build context
 * @param payloads explicit identity payloads, ID zero for invalid content
 * @param count payload count
 * @return false when a token would overflow the u32 token range
 */
bool _dvz_scene_query_encode_payload_ids(
    const DvzSceneQueryBuildContext* ctx, DvzSceneQueryIdPayload* payloads, uint64_t count)
{
    ANN(ctx);
    DvzSceneQueryIdentity* identity = ctx->identity;
    if (identity == NULL)
        return true;
    if (count > 0)
        ANN(payloads);
    uint64_t max_id = 0;
    for (uint64_t i = 0; i < count; i++)
        max_id = payloads[i].id > max_id ? payloads[i].id : max_id;
    uint64_t token_count = identity->blocker ? (max_id > 0 ? 1u : 0u) : max_id;
    if (identity->token_base == 0 ||
        (token_count > 0 && (uint64_t)identity->token_base + token_count - 1u > UINT32_MAX))
    {
        identity->overflow = true;
        return false;
    }
    for (uint64_t i = 0; i < count; i++)
    {
        if (payloads[i].id == 0)
            continue;
        payloads[i].id = identity->blocker ? identity->token_base
                                           : identity->token_base + payloads[i].id - 1u;
    }
    identity->token_count = token_count;
    identity->draw_index_tokens = false;
    return true;
}



/**
 * Reserve identity-pass tokens for a family deriving IDs from the draw index in its shader.
 *
 * @param ctx build context
 * @param count number of draw-index identities
 * @return false when the range does not fit the shader offset or the u32 token range
 */
bool _dvz_scene_query_encode_draw_index(const DvzSceneQueryBuildContext* ctx, uint64_t count)
{
    ANN(ctx);
    DvzSceneQueryIdentity* identity = ctx->identity;
    if (identity == NULL)
        return true;
    uint64_t token_count = identity->blocker ? (count > 0 ? 1u : 0u) : count;
    if (identity->token_base == 0 ||
        (uint64_t)identity->token_base - 1u > DVZ_SCENE_QUERY_TOKEN_MAX_OFFSET ||
        (token_count > 0 && (uint64_t)identity->token_base + token_count - 1u > UINT32_MAX))
    {
        identity->overflow = true;
        return false;
    }
    identity->token_count = token_count;
    identity->draw_index_tokens = true;
    return true;
}
