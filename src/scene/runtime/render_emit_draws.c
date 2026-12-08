/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene FramePlan runtime render draw emission                                                 */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_assertions.h"
#include "_frame_plan_runtime_internal.h"
#include "_scene_shader_abi.h"
#include "datoviz/drp2/stream.h"


/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Convert one normalized render descriptor to framebuffer coordinates.
 *
 * @param desc normalized render descriptor
 * @param cfg emission configuration carrying target extent
 * @return framebuffer-coordinate rectangle
 */
DvzPanelDesc
_render_desc_framebuffer_rect(const DvzPanelDesc* desc, const DvzFramePlanEmitConfig* cfg)
{
    ANN(desc);
    // Share the physical target fallback with planning and texture allocation.
    uint32_t target_width = 0;
    uint32_t target_height = 0;
    _scene_raster_emit_extent(cfg, &target_width, &target_height);
    const float width = (float)target_width;
    const float height = (float)target_height;
    return (DvzPanelDesc){
        .x = desc->x * width,
        .y = desc->y * height,
        .width = desc->width * width,
        .height = desc->height * height,
    };
}


/**
 * Resolve a render-node viewport selection in the actual attachment.
 *
 * TARGET covers the whole attachment. PANEL and PLOT are snapped in the global framebuffer grid,
 * then translated by the attachment origin and bounded by its extent.
 *
 * @param render the render node
 * @param selection viewport rectangle selection
 * @param cfg emission configuration carrying target extent
 * @param raster_target actual attachment facts
 * @return attachment-space rectangle, or a zero rectangle when empty or unsupported
 */
DvzPanelDesc _render_viewport_rect(
    const DvzFramePlanNode* render, DvzFramePlanViewportRect selection,
    const DvzFramePlanEmitConfig* cfg, DvzSceneRasterTarget raster_target)
{
    ANN(render);
    return _scene_raster_viewport_rect(
        &render->u.render.desc,
        render->u.render.has_plot_desc ? &render->u.render.plot_desc : NULL, selection, cfg,
        raster_target);
}



/**
 * Resolve a viewport selection in an actual attachment from normalized panel rectangles.
 *
 * TARGET covers the whole attachment. PANEL and PLOT are snapped in the global framebuffer grid,
 * then translated by the attachment origin and bounded by its extent. Draw emission and queries
 * share this resolution.
 *
 * @param panel_desc normalized panel rectangle
 * @param plot_desc normalized plot rectangle, or NULL when the node has none
 * @param selection viewport rectangle selection
 * @param cfg emission configuration carrying target extent
 * @param raster_target actual attachment facts
 * @return attachment-space rectangle, or a zero rectangle when empty or unsupported
 */
DvzPanelDesc _scene_raster_viewport_rect(
    const DvzPanelDesc* panel_desc, const DvzPanelDesc* plot_desc,
    DvzFramePlanViewportRect selection, const DvzFramePlanEmitConfig* cfg,
    DvzSceneRasterTarget raster_target)
{
    ANN(panel_desc);
    if (!_scene_raster_target_supported(raster_target))
        return (DvzPanelDesc){0};
    if (selection == DVZ_FRAME_PLAN_VIEWPORT_TARGET)
        return (DvzPanelDesc){.width = (float)raster_target.width,
                              .height = (float)raster_target.height};
    DvzPanelDesc viewport = _render_desc_framebuffer_rect(panel_desc, cfg);
    if (selection == DVZ_FRAME_PLAN_VIEWPORT_PLOT && plot_desc != NULL)
        viewport = _render_desc_framebuffer_rect(plot_desc, cfg);
    return _scene_raster_domain_rect(viewport, raster_target);
}



/**
 * Resolve a render-node scissor selection in the actual attachment.
 *
 * @param render the render node
 * @param selection clip rectangle selection
 * @param cfg emission configuration carrying target extent
 * @param raster_target actual attachment facts
 * @return attachment-space rectangle, or a zero rectangle when empty or unsupported
 */
static DvzPanelDesc _render_scissor_rect(
    const DvzFramePlanNode* render, DvzFramePlanClipRect selection,
    const DvzFramePlanEmitConfig* cfg, DvzSceneRasterTarget raster_target)
{
    ANN(render);
    return _scene_raster_scissor_rect(
        &render->u.render.desc,
        render->u.render.has_plot_desc ? &render->u.render.plot_desc : NULL, selection, cfg,
        raster_target);
}



/**
 * Resolve a clip selection in an actual attachment from normalized panel rectangles.
 *
 * @param panel_desc normalized panel rectangle
 * @param plot_desc normalized plot rectangle, or NULL when the node has none
 * @param selection clip rectangle selection
 * @param cfg emission configuration carrying target extent
 * @param raster_target actual attachment facts
 * @return attachment-space rectangle, or a zero rectangle when empty or unsupported
 */
DvzPanelDesc _scene_raster_scissor_rect(
    const DvzPanelDesc* panel_desc, const DvzPanelDesc* plot_desc, DvzFramePlanClipRect selection,
    const DvzFramePlanEmitConfig* cfg, DvzSceneRasterTarget raster_target)
{
    ANN(panel_desc);
    DvzPanelDesc scissor = _render_desc_framebuffer_rect(panel_desc, cfg);
    if (selection == DVZ_FRAME_PLAN_CLIP_RECT_PLOT && plot_desc != NULL)
        scissor = _render_desc_framebuffer_rect(plot_desc, cfg);
    return _scene_raster_domain_rect(scissor, raster_target);
}



/**
 * Resolve a draw's physical columns from the exact renderer rectangle selection.
 *
 * @param plan finalized frame plan
 * @param render render node
 * @param visual_index metadata index
 * @param cfg physical emission configuration
 * @param out_columns covered physical columns
 * @return whether actual attachment and metadata resolution succeeded
 */
bool _scene_frame_plan_draw_columns(
    const DvzFramePlan* plan, const DvzFramePlanNode* render, uint32_t visual_index,
    const DvzFramePlanEmitConfig* cfg, uint64_t* out_columns)
{
    ANN(out_columns);
    *out_columns = 0;
    DvzPanelDesc viewport = {0};
    DvzPanelDesc scissor = {0};
    if (!_scene_frame_plan_draw_rects(plan, render, visual_index, cfg, &viewport, &scissor))
        return false;
    *out_columns = _scene_raster_columns(viewport, scissor);
    return true;
}



/**
 * Resolve a draw's actual viewport and scissor in its attachment, as the draw emission does.
 *
 * Both rectangles are in physical attachment pixels, after the raster snap and target clamp.
 *
 * @param plan finalized frame plan
 * @param render render node
 * @param visual_index metadata index
 * @param cfg physical emission configuration
 * @param out_viewport output viewport rectangle
 * @param out_scissor output scissor rectangle
 * @return whether actual attachment and metadata resolution succeeded
 */
bool _scene_frame_plan_draw_rects(
    const DvzFramePlan* plan, const DvzFramePlanNode* render, uint32_t visual_index,
    const DvzFramePlanEmitConfig* cfg, DvzPanelDesc* out_viewport, DvzPanelDesc* out_scissor)
{
    ANN(plan);
    ANN(render);
    ANN(out_viewport);
    ANN(out_scissor);
    *out_viewport = (DvzPanelDesc){0};
    *out_scissor = (DvzPanelDesc){0};
    if (render->type != DVZ_FRAME_PLAN_NODE_RENDER || visual_index >= render->u.render.visual_count)
        return false;
    const DvzFramePlanVisualMeta* meta = &render->u.render.visual_metadata[visual_index];
    DvzSceneRasterTarget target = {0};
    if (!_scene_frame_plan_draw_target(plan, render, cfg, &target))
        return false;
    *out_viewport = _render_viewport_rect(render, meta->viewport_rect, cfg, target);
    *out_scissor = _render_scissor_rect(render, meta->clip_rect, cfg, target);
    return true;
}



/**
 * Resolve the actual attachment one render node draws into, as the draw emission does.
 *
 * @param plan finalized frame plan
 * @param render render node
 * @param cfg physical emission configuration
 * @param out_target output attachment facts, zero on failure
 * @return whether the attachment could be resolved
 */
bool _scene_frame_plan_draw_target(
    const DvzFramePlan* plan, const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    DvzSceneRasterTarget* out_target)
{
    ANN(plan);
    ANN(render);
    ANN(out_target);
    *out_target = (DvzSceneRasterTarget){0};
    if (render->type != DVZ_FRAME_PLAN_NODE_RENDER)
        return false;
    const DvzFrameGraphPass* pass = _graph_pass_for_render(plan, render);
    DvzSceneRasterTarget target = _scene_frame_plan_raster_target(plan, pass, render, cfg);
    if (target.width == 0 || target.height == 0)
        return false;
    *out_target = target;
    return true;
}



/**
 * Emit one panel's already-prepared draws inside an open render pass.
 *
 * @param stream destination DRP2 command stream.
 * @param render render node whose viewport/scissor and visuals are emitted.
 * @param cfg emission configuration carrying target extent
 * @param raster_target actual attachment facts
 * @param render_pass_id active render-pass id.
 * @param draws prepared draw descriptors.
 * @param draw_count number of prepared draw descriptors.
 * @param cache optional state cache shared across panels in the same render pass.
 * @return true when all draw commands were emitted successfully, false otherwise.
 */
bool _emitter_emit_render_multi_draws(
    DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    const DvzFramePlanEmitConfig* cfg, uint64_t render_pass_id, const SceneDrawPacket* draws,
    uint32_t draw_count, DvzSceneRasterTarget raster_target, SceneRenderStateCache* cache)
{
    ANN(stream);
    ANN(render);
    ANN(draws);

    if (!_scene_raster_target_supported(raster_target))
        return false;

    DvzPanelDesc viewport =
        _render_viewport_rect(render, DVZ_FRAME_PLAN_VIEWPORT_PANEL, cfg, raster_target);
    if (!(viewport.width > 0) || !(viewport.height > 0))
        return true;
    bool ok =
        dvz_drp2_stream_set_viewport(
            stream, render_pass_id, viewport.x, viewport.y, viewport.width, viewport.height) &&
        dvz_drp2_stream_set_scissor(
            stream, render_pass_id, viewport.x, viewport.y, viewport.width, viewport.height);

    DvzPanelDesc active_scissor = viewport;
    DvzPanelDesc active_viewport = viewport;
    uint64_t last_pipeline = (cache != NULL) ? cache->pipeline_id : 0;
    uint64_t last_bg_set0 = (cache != NULL) ? cache->bg_set0 : 0;
    uint64_t last_bg_set1 = 0;
    uint64_t last_bg_set2 = 0;
    uint64_t last_bg_set3 = 0;
    uint32_t work_count = render->u.render.draw_span_count > 0 ?
                              render->u.render.draw_span_count : draw_count;
    for (uint32_t work = 0; ok && work < work_count; work++)
    {
        uint32_t d = work;
        const DvzFramePlanDrawSpan* span = render->u.render.draw_span_count > 0 ?
                                             &render->u.render.draw_spans[work] : NULL;
        if (span != NULL)
        {
            for (d = 0; d < draw_count; d++)
                if (draws[d].visual_slot == span->visual_slot)
                    break;
            if (d == draw_count)
                return false;
        }
        SceneDrawPacket packet = draws[d];
        // A windowed packet draws every window from index zero; an index span cannot select a
        // sub-range of it.
        if (span != NULL && span->indexed_range && packet.storage_window_count > 0)
            return false;
        if (span != NULL && span->indexed_range)
        {
            if (!packet.indexed || span->first_index < packet.first_index ||
                (uint64_t)span->first_index + span->index_count >
                                      (uint64_t)packet.first_index + packet.index_count)
                return false;
            packet.first_index = span->first_index;
            packet.index_count = span->index_count;
        }
        DvzPanelDesc draw_viewport =
            _render_viewport_rect(render, packet.viewport_rect, cfg, raster_target);
        DvzPanelDesc draw_scissor =
            _render_scissor_rect(render, packet.clip_rect, cfg, raster_target);
        if (_scene_raster_columns(draw_viewport, draw_scissor) == 0)
            continue;
        if (draw_viewport.x != active_viewport.x || draw_viewport.y != active_viewport.y ||
            draw_viewport.width != active_viewport.width ||
            draw_viewport.height != active_viewport.height)
        {
            ok = ok && dvz_drp2_stream_set_viewport(
                           stream, render_pass_id, draw_viewport.x, draw_viewport.y,
                           draw_viewport.width, draw_viewport.height);
            active_viewport = draw_viewport;
        }
        if (draw_scissor.x != active_scissor.x || draw_scissor.y != active_scissor.y ||
            draw_scissor.width != active_scissor.width ||
            draw_scissor.height != active_scissor.height)
        {
            ok = ok && dvz_drp2_stream_set_scissor(
                           stream, render_pass_id, draw_scissor.x, draw_scissor.y,
                           draw_scissor.width, draw_scissor.height);
            active_scissor = draw_scissor;
        }
        if (packet.pipeline_id != last_pipeline)
        {
            ok = ok && dvz_drp2_stream_set_pipeline(stream, render_pass_id, packet.pipeline_id);
            last_pipeline = packet.pipeline_id;
            last_bg_set0 = 0;
            last_bg_set1 = 0;
            last_bg_set2 = 0;
            last_bg_set3 = 0;
        }
        if (packet.bg_set0 != 0 && packet.bg_set0 != last_bg_set0)
        {
            ok = ok && dvz_drp2_stream_set_bind_group(stream, render_pass_id, 0, packet.bg_set0);
            last_bg_set0 = packet.bg_set0;
        }
        if (packet.bg_set1 != 0 && packet.bg_set1 != last_bg_set1)
        {
            ok = ok && dvz_drp2_stream_set_bind_group(stream, render_pass_id, 1, packet.bg_set1);
            last_bg_set1 = packet.bg_set1;
        }
        if (packet.bg_set2 != 0 && packet.bg_set2 != last_bg_set2)
        {
            ok = ok && dvz_drp2_stream_set_bind_group(stream, render_pass_id, 2, packet.bg_set2);
            last_bg_set2 = packet.bg_set2;
        }
        if (packet.bg_set3 != 0 && packet.bg_set3 != last_bg_set3)
        {
            ok =
                ok && dvz_drp2_stream_set_bind_group(
                          stream, render_pass_id, DVZ_SCENE_DEPTH_PEEL_BIND_SET, packet.bg_set3);
            last_bg_set3 = packet.bg_set3;
        }
        if (packet.storage_window_count > 0)
            ok = ok && _scene_draw_packet_emit_windows(
                           stream, render_pass_id, &packet, &last_bg_set1);
        else
            ok = ok && _scene_draw_packet_emit(stream, render_pass_id, &packet);
    }

    if (cache != NULL)
    {
        cache->pipeline_id = last_pipeline;
        cache->bg_set0 = last_bg_set0;
    }

    return ok;
}



/**
 * Emit a WBOIT resolve pass into the final color target.
 *
 * @param stream destination DRP2 command stream.
 * @param render resolve render node.
 * @param viewport attachment-local resolve viewport.
 * @param render_pass_id active render-pass id.
 * @param targets WBOIT target ids.
 * @return whether all commands were emitted.
 */
bool _emitter_emit_wboit_resolve(
    DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    const DvzPanelDesc* viewport, uint64_t render_pass_id, const SceneWorkRuntime* runtime)
{
    ANN(stream);
    ANN(render);
    ANN(viewport);
    ANN(runtime);

    return dvz_drp2_stream_set_viewport(
               stream, render_pass_id, viewport->x, viewport->y, viewport->width,
               viewport->height) &&
           dvz_drp2_stream_set_scissor(
               stream, render_pass_id, viewport->x, viewport->y, viewport->width,
               viewport->height) &&
           dvz_drp2_stream_set_pipeline(stream, render_pass_id, runtime->resolve_pipeline_id) &&
           dvz_drp2_stream_set_bind_group(stream, render_pass_id, 0, runtime->resolve_bg_id) &&
           dvz_drp2_stream_draw(stream, render_pass_id, 3, 1, 0, 0);
}
