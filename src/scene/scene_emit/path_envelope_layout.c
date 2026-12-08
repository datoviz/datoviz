/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene path envelope query context and request-scoped panel layouts                           */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>

#include "scene_emit/path_envelope_layout.h"

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "core/raster_rect.h"
#include "frame_plan/emit.h"
#include "runtime/_render_pass.h"
#include "scene_emit/scene_emit.h"

#if DVZ_PATH_AUTO_RASTER_MAX_EXTENT != DVZ_SCENE_RASTER_MAX_EXTENT
#error "AUTO and Scene raster extent limits must agree"
#endif


/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Add a concrete format to a bounded set without losing an unsupported format.
 *
 * @param formats format set
 * @param count set size
 * @param format concrete format
 * @return whether the set can represent the format
 */
static bool _auto_format(uint32_t* formats, uint32_t* count, uint32_t format)
{
    for (uint32_t i = 0; i < *count; i++)
        if (formats[i] == format)
            return true;
    if (format == 0 || *count >= DVZ_PATH_AUTO_FORMATS)
        return false;
    formats[(*count)++] = format;
    return true;
}



/**
 * Resolve a graph resource by its declared identity.
 *
 * @param plan current plan
 * @param id resource identity
 * @return resource, or NULL
 */
static const DvzFrameGraphResource* _auto_resource(const DvzFramePlan* plan, const char* id)
{
    for (uint32_t i = 0; i < plan->graph_resource_count; i++)
        if (strcmp(plan->graph_resources[i].id, id) == 0)
            return &plan->graph_resources[i];
    return NULL;
}



/**
 * Retain categorical attachment operations without resource identities or clear values.
 *
 * @param out one draw's facts
 * @param attachment ordered attachment declaration
 */
static void _auto_attachment_settings(
    DvzPathAutoRenderFacts* out, const DvzFrameGraphAttachment* attachment)
{
    const uint64_t settings[] = {
        attachment->load_op, attachment->store_op, attachment->access,
        attachment->resolve_resource_id[0] != '\0', attachment->resolve_mode,
    };
    for (uint32_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++)
        out->settings_signature = _path_auto_settings_mix(out->settings_signature, settings[i]);
}



/**
 * Accumulate the actual render settings and raster footprint of one attachment draw.
 *
 * Resource sample counts are already lowered by the ordinary composition planner. Unknown
 * resource/settings facts mark the domain unknown instead of guessing a measured context.
 *
 * @param plan current plan
 * @param render render node
 * @param visual_index metadata index
 * @param cfg actual emission configuration
 * @param out accumulated facts, initially zero
 * @return whether the draw rectangles and metadata were resolved
 */
static bool _auto_render_draw(
    const DvzFramePlan* plan, const DvzFramePlanNode* render, uint32_t visual_index,
    const DvzFramePlanEmitConfig* cfg, DvzPathAutoRenderFacts* out)
{
    if (plan == NULL || cfg == NULL || out == NULL || render == NULL ||
        render->type != DVZ_FRAME_PLAN_NODE_RENDER ||
        visual_index >= render->u.render.visual_count)
        return false;
    out->known = out->draws == 0 || out->known;
    if ((cfg->shader_format != DVZ_SCENE_SHADER_FORMAT_GLSL &&
         cfg->shader_format != DVZ_SCENE_SHADER_FORMAT_WGSL) ||
        (cfg->color_pipeline != DVZ_COLOR_PIPELINE_LINEAR_SRGB &&
         cfg->color_pipeline != DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND))
        out->known = false;
    if (out->draws == UINT32_MAX)
        return false;
    out->draws++;
    const DvzFramePlanVisualMeta* meta = &render->u.render.visual_metadata[visual_index];
    const uint64_t settings[] = {
        meta->renderable_kind, meta->desc_kind, meta->topology, meta->alpha_mode,
        meta->draw_depth_policy, meta->draw_blend_policy, meta->draw_blend_mode,
        meta->draw_shader_feature_mask, meta->draw_bind_group_layout_mask,
        meta->draw_has_raster_state, meta->draw_cull_mode, meta->draw_front_face,
    };
    for (uint32_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++)
        out->settings_signature = _path_auto_settings_mix(out->settings_signature, settings[i]);
    out->flags |= cfg->shader_format == DVZ_SCENE_SHADER_FORMAT_WGSL ? DVZ_PATH_AUTO_DRAW_WGSL : 0;
    out->flags |= cfg->color_pipeline == DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND
                      ? DVZ_PATH_AUTO_DRAW_LEGACY : 0;
    out->flags |= (cfg->flags & DVZ_FRAME_PLAN_EMIT_TRANSPARENT) != 0
                      ? DVZ_PATH_AUTO_DRAW_TRANSPARENT : 0;
    out->flags |= meta->depth_test_enabled ? DVZ_PATH_AUTO_DRAW_DEPTH : 0;
    out->flags |= meta->scene_occluded ? DVZ_PATH_AUTO_DRAW_SCENE_OCCLUDED : 0;
    out->flags |= meta->volume_occluded ? DVZ_PATH_AUTO_DRAW_VOLUME_OCCLUDED : 0;
    out->flags |= meta->draw_overlay_composite ? DVZ_PATH_AUTO_DRAW_OVERLAY : 0;
    uint32_t role = (uint32_t)_frame_plan_render_pass_role(render);
    if (role >= 32)
        out->known = false;
    else
        out->pass_mask |= 1u << role;
    if (role == DVZ_FRAME_PLAN_RENDER_PASS_GBUFFER)
        out->flags |= DVZ_PATH_AUTO_DRAW_CAPTURE;
    if (meta->depth_test_enabled)
    {
        if ((uint32_t)meta->depth_compare_op >= 32)
            out->known = false;
        else
            out->depth_compare_mask |= 1u << meta->depth_compare_op;
    }
    DvzPanelDesc viewport = {0}, scissor = {0};
    DvzSceneRasterTarget target = {0};
    if (!_scene_frame_plan_draw_rects(plan, render, visual_index, cfg, &viewport, &scissor) ||
        !_scene_frame_plan_draw_target(plan, render, cfg, &target))
        return false;
    out->flags |= target.panel_local ? DVZ_PATH_AUTO_DRAW_LOCAL : 0;
    double w = fmax(0, fmin(viewport.x + viewport.width, scissor.x + scissor.width) -
                           fmax(viewport.x, scissor.x));
    double h = fmax(0, fmin(viewport.y + viewport.height, scissor.y + scissor.height) -
                           fmax(viewport.y, scissor.y));
    out->raster_width_min = out->raster_width_max = w;
    out->raster_height_min = out->raster_height_max = h;
    const double rectangles[] = {viewport.x, viewport.y, viewport.width, viewport.height,
                                 scissor.x, scissor.y, scissor.width, scissor.height};
    for (uint32_t i = 0; i < sizeof(rectangles) / sizeof(rectangles[0]); i++)
        if (!isfinite(rectangles[i]))
            out->known = false;
    if (!_path_auto_render_dimensions_valid(out))
        out->known = false;
    double pixels = w * h;
    if (!isfinite(pixels) || pixels >= 18446744073709551616.0 ||
        (uint64_t)pixels > UINT64_MAX - out->raster_pixels)
        return false;
    out->raster_pixels += (uint64_t)pixels;
    const DvzFrameGraphPass* pass = NULL;
    if (render->u.render.has_graph_pass_index)
    {
        if (render->u.render.graph_pass_index >= plan->graph_pass_count)
            return false;
        pass = &plan->graph_passes[render->u.render.graph_pass_index];
    }
    out->settings_signature = _path_auto_settings_mix(
        out->settings_signature, pass != NULL ? (uint64_t)pass->kind : 0);
    uint32_t samples = 1;
    uint32_t colors = pass != NULL ? pass->color_attachment_count : 1;
    if (colors > DVZ_FRAME_PLAN_MAX_GRAPH_COLOR_ATTACHMENTS)
        return false;
    if (colors > out->max_color_attachments)
        out->max_color_attachments = colors;
    out->settings_signature = _path_auto_settings_mix(out->settings_signature, colors);
    for (uint32_t i = 0; i < colors; i++)
    {
        if (pass != NULL)
            _auto_attachment_settings(out, &pass->color_attachments[i]);
        const char* id = pass != NULL ? pass->color_attachments[i].resource_id : "rt";
        const DvzFrameGraphResource* resource = _auto_resource(plan, id);
        uint32_t format = _render_pass_scene_color_target_format(cfg);
        if (strcmp(id, "rt") != 0)
        {
            if (resource == NULL)
                out->known = false;
            else if (resource->format != 0)
                format = resource->format;
        }
        if (!_auto_format(out->colors, &out->color_count, format))
            out->known = false;
        // Attachment order and each declared sample count are part of the pipeline tuple,
        // even when the aggregate format/sample sets are unchanged.
        out->settings_signature = _path_auto_settings_mix(out->settings_signature, format);
        out->settings_signature = _path_auto_settings_mix(
            out->settings_signature,
            resource != NULL && resource->sample_count > 0 ? resource->sample_count : 1);
        if (i == 0 && resource != NULL && resource->sample_count > 0)
            samples = resource->sample_count;
    }
    if (pass != NULL)
    {
        out->flags |= pass->alpha_to_coverage ? DVZ_PATH_AUTO_DRAW_A2C : 0;
        if (pass->has_depth_attachment)
        {
            _auto_attachment_settings(out, &pass->depth_attachment);
            const DvzFrameGraphResource* depth =
                _auto_resource(plan, pass->depth_attachment.resource_id);
            if (depth == NULL || !_auto_format(out->depths, &out->depth_count, depth->format))
                out->known = false;
            else if (depth->sample_count > 0 && depth->sample_count < samples)
                samples = depth->sample_count;
            out->settings_signature = _path_auto_settings_mix(out->settings_signature, 1);
            out->settings_signature = _path_auto_settings_mix(
                out->settings_signature, depth != NULL ? depth->format : 0);
            out->settings_signature = _path_auto_settings_mix(
                out->settings_signature,
                depth != NULL && depth->sample_count > 0 ? depth->sample_count : 1);
        }
        else
            out->settings_signature = _path_auto_settings_mix(out->settings_signature, 0);
        out->settings_signature = _path_auto_settings_mix(
            out->settings_signature, pass->has_stencil_attachment);
        if (pass->has_stencil_attachment)
        {
            _auto_attachment_settings(out, &pass->stencil_attachment);
            const DvzFrameGraphResource* stencil =
                _auto_resource(plan, pass->stencil_attachment.resource_id);
            if (stencil == NULL || stencil->format == 0)
                out->known = false;
            out->settings_signature = _path_auto_settings_mix(
                out->settings_signature, stencil != NULL ? stencil->format : 0);
            out->settings_signature = _path_auto_settings_mix(
                out->settings_signature,
                stencil != NULL && stencil->sample_count > 0 ? stencil->sample_count : 1);
        }
    }
    else
    {
        out->settings_signature = _path_auto_settings_mix(out->settings_signature, 0);
        out->settings_signature = _path_auto_settings_mix(out->settings_signature, 0);
    }
    uint32_t bit = 0, power = 1;
    while (power < samples && bit < 31)
    {
        power <<= 1;
        bit++;
    }
    if (power != samples)
        out->known = false;
    else
        out->sample_mask |= 1u << bit;
    return true;
}



bool _scene_path_auto_render_accumulate(
    const DvzFramePlan* plan, const DvzFramePlanNode* render, uint32_t visual_index,
    const DvzFramePlanEmitConfig* cfg, DvzPathAutoRenderFacts* out)
{
    if (out == NULL)
        return false;
    DvzPathAutoRenderFacts draw = {0};
    if (!_auto_render_draw(plan, render, visual_index, cfg, &draw))
        return false;
    return _path_auto_render_add_draw(out, &draw);
}

/**
 * Plan one panel through the ordinary render-plan builder and record its attachment layouts.
 *
 * Current composition and panel allocation are rebuilt in the given context. No DRP2 stream is
 * emitted, no success hook is called, and no resource or producer stamp is committed. The scoped
 * raster fields, technique-uniform workspace and composition timing are restored on every path.
 *
 * @param panel the panel
 * @param context the query context
 * @param slots output layouts, one per panel attachment, zero-initialized by the caller
 * @return whether the panel render plan succeeded
 */
static bool _layout_plan_panel(
    const DvzPanel* panel, const DvzPathEnvelopeQueryContext* context,
    DvzPathEnvelopeLayoutSlot* slots)
{
    DvzFigure* figure = panel->figure;
    uint32_t pi = 0;
    while (pi < figure->panel_count && &figure->panels[pi] != panel)
        pi++;
    if (pi == figure->panel_count || !context->target_supported)
        return false;
    DvzScene* scene = figure->scene;
    DvzPanel* mutable_panel = &figure->panels[pi];
    DvzCapabilitySnapshot caps = context->caps;
    const DvzFramePlanEmitConfig* cfg = &context->cfg;

    // Scoped emission fields and planner workspace, restored byte for byte below.
    const bool was_active = figure->emit_target_active;
    const uint32_t was_width = figure->emit_target_width;
    const uint32_t was_height = figure->emit_target_height;
    const uint64_t was_limit = figure->emit_max_buffer_size;
    const float was_device_scale_x = figure->device_scale_x;
    const float was_device_scale_y = figure->device_scale_y;
    const float was_render_scale = figure->render_scale;
    const float was_user_scale = figure->user_scale;
    const uint64_t was_composition_ns = mutable_panel->composition_ns;
    DvzSceneTechniqueState was_techniques;
    dvz_memcpy(
        &was_techniques, sizeof(was_techniques), &mutable_panel->techniques,
        sizeof(was_techniques));
    figure->emit_target_active = true;
    figure->emit_target_width = cfg->target_width;
    figure->emit_target_height = cfg->target_height;
    figure->emit_max_buffer_size = caps.max_buffer_size;
    // The ordinary planner reads these scalars for technique viewports. Keep it in the same
    // successful context as the envelope width and raster target, even after a failed emit.
    // This is a read-only planning scope: no screen-space cache preparation or dirtying runs.
    figure->device_scale_x = _scene_scale_or_one(cfg->device_scale_x);
    figure->device_scale_y = _scene_scale_or_one(cfg->device_scale_y);
    figure->render_scale = _scene_scale_or_one(cfg->render_scale);
    figure->user_scale = _scene_scale_or_one(cfg->user_scale);

    scene->test.path_query_layout_plans++;
    DvzFramePlan* plan = dvz_frame_plan("path_query_layout", 0);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    bool ok = plan != NULL && _scene_emit_panel_render_caps(
                                 figure, pi, plan, "path_query_layout", &caps, &report);
    if (ok && scene->test.fail_path_query_layout)
    {
        // Test hook: fail after the planner wrote its workspace, once.
        scene->test.fail_path_query_layout = false;
        ok = false;
    }
    for (uint32_t ni = 0; ok && ni < plan->count; ni++)
    {
        const DvzFramePlanNode* node = &plan->nodes[ni];
        if (node->type != DVZ_FRAME_PLAN_NODE_RENDER || node->u.render.picking)
            continue;
        bool resolved = false, failed = false;
        DvzSceneRasterTarget raster = {0};
        for (uint32_t vi = 0; vi < node->u.render.visual_count; vi++)
        {
            const uint64_t serial = node->u.render.visual_metadata[vi].source_attach_serial;
            uint32_t ai = 0;
            while (ai < panel->visual_count && panel->visuals[ai].attach_serial != serial)
                ai++;
            if (serial == 0 || ai == panel->visual_count)
                continue;
            DvzPathEnvelopeLayoutSlot* slot = &slots[ai];
            if (!resolved)
            {
                // One draw target per render node, resolved only when an attachment needs it.
                resolved = true;
                failed = !_scene_frame_plan_draw_target(plan, node, cfg, &raster);
            }
            if (failed)
            {
                slot->failed = true;
                continue;
            }
            DvzPathLineDrawLayout layout = {
                .valid = true,
                .uniform = true,
                .max_buffer_size = caps.max_buffer_size,
                .target_width = cfg->target_width,
                .target_height = cfg->target_height,
                .raster_width = raster.width,
                .raster_height = raster.height,
                .panel_local = raster.panel_local,
                .origin_x = raster.origin_x,
                .origin_y = raster.origin_y,
                .global_width = raster.global_width,
                .global_height = raster.global_height,
            };
            DvzPathLineDrawLayout* out = &slot->layout;
            if (!out->valid)
                *out = layout;
            else if (
                out->raster_width != layout.raster_width ||
                out->raster_height != layout.raster_height ||
                out->panel_local != layout.panel_local || out->origin_x != layout.origin_x ||
                out->origin_y != layout.origin_y || out->global_width != layout.global_width ||
                out->global_height != layout.global_height)
                out->uniform = false;
            if (!_scene_path_auto_render_accumulate(plan, node, vi, cfg, &out->auto_render))
                slot->failed = true;
        }
    }
    dvz_frame_plan_destroy(plan);
    figure->emit_target_active = was_active;
    figure->emit_target_width = was_width;
    figure->emit_target_height = was_height;
    figure->emit_max_buffer_size = was_limit;
    figure->device_scale_x = was_device_scale_x;
    figure->device_scale_y = was_device_scale_y;
    figure->render_scale = was_render_scale;
    figure->user_scale = was_user_scale;
    dvz_memcpy(
        &mutable_panel->techniques, sizeof(mutable_panel->techniques), &was_techniques,
        sizeof(was_techniques));
    mutable_panel->composition_ns = was_composition_ns;
    return ok;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the one render context a query of this figure reasons in.
 *
 * The latest successful emission's capabilities and effective configuration, physical target
 * included, when the figure has one. Before the first success: the default capability snapshot
 * and emission configuration, at the figure's current scales, with the logical size at the
 * device scale as the physical target. A failed emission never changes this context.
 *
 * @param figure the figure
 * @return the context; `target_supported` false when its target is not a supported extent
 */
DvzPathEnvelopeQueryContext _scene_path_envelope_query_context(const DvzFigure* figure)
{
    ANN(figure);
    DvzPathEnvelopeQueryContext context = {0};
    if (figure->has_committed_render_context)
    {
        context.committed = true;
        context.caps = figure->committed_render_caps;
        context.cfg = figure->committed_render_cfg;
        context.exec = figure->committed_render_exec;
    }
    else
    {
        context.caps = dvz_capability_snapshot();
        context.cfg = dvz_frame_plan_emit_config();
        context.cfg.device_scale_x = _scene_scale_or_one(figure->device_scale_x);
        context.cfg.device_scale_y = _scene_scale_or_one(figure->device_scale_y);
        context.cfg.render_scale = _scene_scale_or_one(figure->render_scale);
        context.cfg.user_scale = _scene_scale_or_one(figure->user_scale);
        const double w = floor((double)figure->width * context.cfg.device_scale_x + .5);
        const double h = floor((double)figure->height * context.cfg.device_scale_y + .5);
        const bool fits = w >= 1.0 && h >= 1.0 && w <= DVZ_SCENE_RASTER_MAX_EXTENT &&
                          h <= DVZ_SCENE_RASTER_MAX_EXTENT;
        context.cfg.target_width = fits ? (uint32_t)w : 0;
        context.cfg.target_height = fits ? (uint32_t)h : 0;
    }
    const uint32_t tw = context.cfg.target_width;
    const uint32_t th = context.cfg.target_height;
    context.target_supported = tw > 0 && th > 0 && tw <= DVZ_SCENE_RASTER_MAX_EXTENT &&
                               th <= DVZ_SCENE_RASTER_MAX_EXTENT;
    context.limits = _path_envelope_limits_for(context.caps.max_buffer_size);
    return context;
}



/**
 * Return the screen-space style scale of a query context, as `_scene_screen_scale` forms it.
 *
 * @param context the context
 * @return the device scale averaged over both axes, times the user scale
 */
float _scene_path_envelope_context_screen_scale(const DvzPathEnvelopeQueryContext* context)
{
    ANN(context);
    float sx = _scene_scale_or_one(context->cfg.device_scale_x);
    float sy = _scene_scale_or_one(context->cfg.device_scale_y);
    float user = _scene_scale_or_one(context->cfg.user_scale);
    return 0.5f * (sx + sy) * user;
}



/**
 * Initialize an empty request scope.
 *
 * @param scope the scope
 */
void _scene_path_envelope_layout_scope_init(DvzPathEnvelopeLayoutScope* scope)
{
    ANN(scope);
    dvz_memset(scope, sizeof(*scope), 0, sizeof(*scope));
}



/**
 * Release a request scope; it is empty again afterwards.
 *
 * @param scope the scope, may be NULL
 */
void _scene_path_envelope_layout_scope_destroy(DvzPathEnvelopeLayoutScope* scope)
{
    if (scope == NULL)
        return;
    dvz_free(scope->slots);
    dvz_memset(scope, sizeof(*scope), 0, sizeof(*scope));
}



/**
 * Return the query context of a figure, resolved once per scope.
 *
 * A scope used for another figure is reset first.
 *
 * @param scope the scope
 * @param figure the figure
 * @return the context, owned by the scope
 */
const DvzPathEnvelopeQueryContext*
_scene_path_envelope_scope_context(DvzPathEnvelopeLayoutScope* scope, const DvzFigure* figure)
{
    ANN(scope);
    ANN(figure);
    if (scope->figure != figure)
    {
        _scene_path_envelope_layout_scope_destroy(scope);
        scope->context = _scene_path_envelope_query_context(figure);
        scope->figure = figure;
    }
    return &scope->context;
}



/**
 * Return the current layout of one attachment, planning its panel once per scope.
 *
 * A failed panel plan stays failed for the rest of the scope: every attachment of that panel
 * then fails closed without planning again.
 *
 * @param scope the scope
 * @param panel the panel
 * @param attach the attachment, held by `panel`
 * @param out output layout; `uniform` false when the attachment's draws disagree
 * @return whether the attachment has a current layout
 */
bool _scene_path_envelope_scope_layout(
    DvzPathEnvelopeLayoutScope* scope, const DvzPanel* panel, const DvzPanelAttach* attach,
    DvzPathLineDrawLayout* out)
{
    ANN(scope);
    ANN(panel);
    ANN(attach);
    ANN(out);
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    if (panel->figure == NULL || panel->figure->scene == NULL)
        return false;
    const DvzPathEnvelopeQueryContext* context =
        _scene_path_envelope_scope_context(scope, panel->figure);
    if (!scope->planned || scope->panel != panel)
    {
        dvz_free(scope->slots);
        scope->slots = NULL;
        scope->slot_count = 0;
        scope->panel = panel;
        scope->planned = true;
        scope->ok = false;
        if (panel->visual_count > 0)
        {
            scope->slots = (DvzPathEnvelopeLayoutSlot*)dvz_calloc(
                panel->visual_count, sizeof(DvzPathEnvelopeLayoutSlot));
            if (scope->slots == NULL)
                return false;
            scope->slot_count = panel->visual_count;
            for (uint32_t ai = 0; ai < panel->visual_count; ai++)
                scope->slots[ai].attach_serial = panel->visuals[ai].attach_serial;
            scope->ok = _layout_plan_panel(panel, context, scope->slots);
        }
    }
    if (!scope->ok)
        return false;
    for (uint32_t ai = 0; ai < scope->slot_count; ai++)
    {
        const DvzPathEnvelopeLayoutSlot* slot = &scope->slots[ai];
        if (slot->attach_serial != attach->attach_serial)
            continue;
        if (slot->failed || !slot->layout.valid)
            return false;
        *out = slot->layout;
        return true;
    }
    return false;
}
