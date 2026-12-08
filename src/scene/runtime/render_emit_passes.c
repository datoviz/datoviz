/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene FramePlan runtime render pass emission                                                 */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <vulkan/vulkan_core.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_frame_plan_runtime_internal.h"
#include "_frame_plan_runtime_upload.h"
#include "_render_pass.h"
#include "_scene.h"
#include "_scene_common_bindings.h"
#include "_scene_resource_key.h"
#include "_scene_shader_abi.h"
#include "_shader_registry.h"
#include "_technique.h"
#include "_visual_pipeline.h"
#include "_visual_pipeline_internal.h"
#include "datoviz/drp2.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/scene.h"
#include "frame_plan/emit.h"
#include "frame_plan/frame_plan.h"
#include "render_contract/render_contract.h"


/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

static uint32_t _render_pass_color_target_formats(
    const DvzFramePlan* plan, const DvzFrameGraphPass* graph_pass,
    const DvzFramePlanEmitConfig* cfg, uint32_t formats[DVZ_DRP2_MAX_COLOR_ATTACHMENTS])
{
    ANN(formats);
    if (graph_pass != NULL && graph_pass->color_attachment_count > 0)
    {
        for (uint32_t i = 0; i < graph_pass->color_attachment_count; i++)
        {
            const DvzFrameGraphAttachment* attachment = &graph_pass->color_attachments[i];
            if (strcmp(attachment->resource_id, "rt") == 0)
            {
                formats[i] = _render_pass_scene_color_target_format(cfg);
                continue;
            }
            const DvzFrameGraphResource* resource =
                _graph_resource_by_id(plan, attachment->resource_id);
            if (resource == NULL)
                return 0;
            formats[i] = resource->format != 0 ? resource->format
                                               : _render_pass_scene_color_target_format(cfg);
        }
        return graph_pass->color_attachment_count;
    }
    formats[0] = _render_pass_scene_color_target_format(cfg);
    return 1;
}


/**
 * Convert one snapped rectangle to a DRP2 render area.
 *
 * @param rect snapped attachment-space rectangle
 * @param area output x, y, width, height
 * @return whether every edge is finite, nonnegative, and within the supported raster extent
 */
static bool _render_area_from_rect(DvzPanelDesc rect, uint32_t area[4])
{
    ANN(area);
    return _scene_raster_edge_u32(rect.x, &area[0]) && _scene_raster_edge_u32(rect.y, &area[1]) &&
           _scene_raster_edge_u32(rect.width, &area[2]) &&
           _scene_raster_edge_u32(rect.height, &area[3]);
}



/**
 * Return the figure-sized raster target used by borrowed and legacy render paths.
 *
 * @param cfg emission configuration
 * @return attachment facts whose grid is the global framebuffer
 */
static DvzSceneRasterTarget _figure_raster_target(const DvzFramePlanEmitConfig* cfg)
{
    DvzSceneRasterTarget target = {0};
    _emit_target_extent(cfg, &target.width, &target.height);
    target.global_width = target.width;
    target.global_height = target.height;
    return target;
}



/**
 * Resolve the shader origin for one texture sampled by a consumer attachment.
 *
 * @param plan source FramePlan
 * @param resource sampled graph resource, or NULL when sampled through the consumer grid
 * @param render consumer render node
 * @param cfg emission configuration
 * @param consumer consumer attachment facts
 * @param out output origin O - C in consumer attachment pixels
 * @return whether the producer placement shares the consumer's unit-scale global grid
 */
static bool _sampled_resource_origin(
    const DvzFramePlan* plan, const DvzFrameGraphResource* resource,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg,
    DvzSceneRasterTarget consumer, float out[2])
{
    ANN(plan);
    ANN(out);
    out[0] = out[1] = 0;
    if (resource == NULL)
        return true;
    DvzSceneRasterPlacement placement = {0};
    return _graph_resource_placement(plan, resource, render, cfg, &placement) &&
           _scene_raster_sampled_origin(placement, consumer, out);
}



/**
 * Return a stable identity for an owned consumer attachment.
 *
 * Sampled-product parameters depend on the consumer origin. Keying them by the consumer's first
 * color attachment keeps simultaneous consumers apart without minting a key per origin value.
 *
 * @param raster_target consumer attachment facts
 * @param pass consumer graph pass, or NULL
 * @return nonzero identity for an owned attachment, zero for the global framebuffer grid
 */
static uint64_t
_sampled_consumer_key(DvzSceneRasterTarget raster_target, const DvzFrameGraphPass* pass)
{
    if (!raster_target.panel_local || pass == NULL || pass->color_attachment_count == 0)
        return 0;
    uint64_t hash = UINT64_C(1469598103934665603);
    for (const char* c = pass->color_attachments[0].resource_id; *c != '\0'; c++)
        hash = (hash ^ (uint8_t)*c) * UINT64_C(1099511628211);
    return hash != 0 ? hash : UINT64_C(1);
}



/**
 * Return the depth attachment resource of a graph pass.
 *
 * @param plan source FramePlan
 * @param pass graph pass, or NULL
 * @return depth resource, or NULL when the pass has none
 */
static const DvzFrameGraphResource*
_graph_pass_depth_resource(const DvzFramePlan* plan, const DvzFrameGraphPass* pass)
{
    ANN(plan);
    if (pass == NULL || !pass->has_depth_attachment)
        return NULL;
    return _graph_resource_by_id(plan, pass->depth_attachment.resource_id);
}



/**
 * Identify a valid panel with no physical pixels in the final framebuffer.
 *
 * @param render render node with a normalized panel rectangle
 * @param cfg emission configuration
 * @return whether its positive panel region snaps empty
 */
static bool _render_panel_raster_empty(
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg)
{
    const DvzPanelDesc desc = render->u.render.desc;
    if (!isfinite(desc.x) || !isfinite(desc.y) || !isfinite(desc.width) ||
        !isfinite(desc.height) || !(desc.width > 0) || !(desc.height > 0))
        return false;
    const DvzSceneRasterTarget target = _figure_raster_target(cfg);
    if (target.width == 0 || target.height == 0)
        return false;
    DvzPanelDesc raster = _scene_raster_rect(_render_desc_framebuffer_rect(&desc, cfg), target);
    return !(raster.width > 0) || !(raster.height > 0);
}



/**
 * Resolve the actual extent and global origin of a typed pass attachment.
 *
 * The first color attachment defines the pass raster grid. Borrowed and figure-sized
 * attachments use the global framebuffer grid. Owned allocations keep their retained origin.
 *
 * @param plan source FramePlan
 * @param graph_pass typed graph pass
 * @param render render node
 * @param cfg emission configuration
 * @return actual attachment facts, with zero extents on resolution failure
 */
DvzSceneRasterTarget _scene_frame_plan_raster_target(
    const DvzFramePlan* plan, const DvzFrameGraphPass* graph_pass, const DvzFramePlanNode* render,
    const DvzFramePlanEmitConfig* cfg)
{
    DvzSceneRasterTarget target = _figure_raster_target(cfg);
    if (graph_pass == NULL || graph_pass->color_attachment_count == 0)
        return target;
    ANN(plan);
    const DvzFrameGraphResource* resource =
        _graph_resource_by_id(plan, graph_pass->color_attachments[0].resource_id);
    DvzSceneRasterPlacement placement = {0};
    if (resource == NULL || !_graph_resource_placement(plan, resource, render, cfg, &placement))
        return (DvzSceneRasterTarget){0};
    if (placement.borrowed)
        return target;
    // Geometry rasterizes one attachment pixel per global pixel; scaled products need their own
    // explicit mapping, which no render pass provides.
    if (placement.scale_x != 1.0f || placement.scale_y != 1.0f)
        return (DvzSceneRasterTarget){0};
    target.width = placement.width;
    target.height = placement.height;
    target.origin_x = placement.origin_x;
    target.origin_y = placement.origin_y;
    target.panel_local = true;
    return _scene_raster_target_supported(target) ? target : (DvzSceneRasterTarget){0};
}



/**
 * Begin one typed render pass with attachment-aware render area, viewport, and scissor.
 *
 * @param stream destination DRP2 stream
 * @param plan source FramePlan
 * @param graph_pass typed graph pass
 * @param render render node
 * @param cfg emission configuration
 * @param pass_id render pass id
 * @param encoder_id command encoder id
 * @param texture_id first color attachment id
 * @param clear_color clear color
 * @param clear whether to clear the first attachment
 * @param clear_full_target whether a borrowed target may be cleared in full
 * @param out_rect output attachment-space rectangle
 * @return whether the pass began successfully
 */
static bool _stream_begin_render_pass_graph_rect(
    DvzDrp2CommandStream* stream, const DvzFramePlan* plan, const DvzFrameGraphPass* graph_pass,
    const DvzFramePlanNode* render, const DvzFramePlanEmitConfig* cfg, uint64_t pass_id,
    uint64_t encoder_id, uint64_t texture_id, const float clear_color[4], bool clear,
    bool clear_full_target, DvzPanelDesc* out_rect)
{
    ANN(stream);
    ANN(plan);
    ANN(render);
    ANN(clear_color);
    ANN(out_rect);
    *out_rect = (DvzPanelDesc){0};
    const DvzSceneRasterTarget raster_target =
        _scene_frame_plan_raster_target(plan, graph_pass, render, cfg);
    if (!_scene_raster_target_supported(raster_target))
        return false;
    // Owned allocations rasterize their full extent, including padding defined by the clear;
    // geometry viewports and presentation select the effective content inside it.
    if (raster_target.panel_local)
        *out_rect = (DvzPanelDesc){
            .width = (float)raster_target.width, .height = (float)raster_target.height};
    else
        *out_rect = _scene_raster_domain_rect(
            _render_desc_framebuffer_rect(&render->u.render.desc, cfg), raster_target);
    if (!(out_rect->width > 0) || !(out_rect->height > 0))
        return false;

    DvzDrp2RenderPassDesc desc = dvz_drp2_render_pass_desc();
    desc.id = pass_id;
    desc.encoder_id = encoder_id;
    if (clear_full_target && !raster_target.panel_local)
    {
        desc.render_area_px[2] = raster_target.width;
        desc.render_area_px[3] = raster_target.height;
    }
    else if (!_render_area_from_rect(*out_rect, desc.render_area_px))
        return false;
    desc.viewport_px[0] = out_rect->x;
    desc.viewport_px[1] = out_rect->y;
    desc.viewport_px[2] = out_rect->width;
    desc.viewport_px[3] = out_rect->height;
    desc.scissor_px[0] = out_rect->x;
    desc.scissor_px[1] = out_rect->y;
    desc.scissor_px[2] = out_rect->width;
    desc.scissor_px[3] = out_rect->height;
    desc.color_attachments[0].texture_id = texture_id;
    desc.color_attachments[0].load_op =
        clear ? DVZ_DRP2_ATTACHMENT_LOAD_CLEAR : DVZ_DRP2_ATTACHMENT_LOAD_LOAD;
    desc.color_attachments[0].store_op = DVZ_DRP2_ATTACHMENT_STORE_STORE;
    desc.color_attachments[0].access = DVZ_DRP2_ATTACHMENT_ACCESS_WRITE;
    desc.color_attachments[0].clear = clear;
    for (uint32_t i = 0; i < 4; i++)
        desc.color_attachments[0].clear_color[i] = clear_color[i];
    return dvz_drp2_stream_begin_render_pass_desc(stream, &desc);
}



static bool _stream_begin_render_pass_panel_rect(
    DvzDrp2CommandStream* stream, const DvzFramePlanEmitConfig* cfg, uint64_t pass_id,
    uint64_t encoder_id, uint64_t texture_id, const float clear_color[4],
    const DvzPanelDesc* region, bool clear, bool clear_full_target)
{
    ANN(stream);
    ANN(clear_color);
    ANN(region);

    const DvzSceneRasterTarget target = _figure_raster_target(cfg);
    DvzPanelDesc rect =
        _scene_raster_domain_rect(_render_desc_framebuffer_rect(region, cfg), target);
    if (!(rect.width > 0) || !(rect.height > 0))
        return false;

    DvzDrp2RenderPassDesc desc = dvz_drp2_render_pass_desc();
    desc.id = pass_id;
    desc.encoder_id = encoder_id;
    if (clear_full_target)
    {
        desc.render_area_px[2] = target.width;
        desc.render_area_px[3] = target.height;
    }
    else if (!_render_area_from_rect(rect, desc.render_area_px))
        return false;
    desc.viewport_px[0] = rect.x;
    desc.viewport_px[1] = rect.y;
    desc.viewport_px[2] = rect.width;
    desc.viewport_px[3] = rect.height;
    desc.scissor_px[0] = rect.x;
    desc.scissor_px[1] = rect.y;
    desc.scissor_px[2] = rect.width;
    desc.scissor_px[3] = rect.height;
    desc.color_attachments[0].texture_id = texture_id;
    desc.color_attachments[0].load_op =
        clear ? DVZ_DRP2_ATTACHMENT_LOAD_CLEAR : DVZ_DRP2_ATTACHMENT_LOAD_LOAD;
    desc.color_attachments[0].store_op = DVZ_DRP2_ATTACHMENT_STORE_STORE;
    desc.color_attachments[0].access = DVZ_DRP2_ATTACHMENT_ACCESS_WRITE;
    desc.color_attachments[0].clear = clear;
    desc.color_attachments[0].clear_color[0] = clear_color[0];
    desc.color_attachments[0].clear_color[1] = clear_color[1];
    desc.color_attachments[0].clear_color[2] = clear_color[2];
    desc.color_attachments[0].clear_color[3] = clear_color[3];
    return dvz_drp2_stream_begin_render_pass_desc(stream, &desc);
}



/**
 * Return prepared runtime work for a render node.
 *
 * @param runtimes prepared runtime work array.
 * @param count runtime work count.
 * @param render render node to find.
 * @return runtime work entry, or NULL when absent.
 */
const SceneWorkRuntime* _work_runtime_for_render(
    const SceneWorkRuntime* runtimes, uint32_t count, const DvzFramePlanNode* render)
{
    ANN(runtimes);
    ANN(render);

    for (uint32_t i = 0; i < count; i++)
    {
        if (runtimes[i].render == render)
            return &runtimes[i];
    }
    return NULL;
}



/**
 * Return prepared runtime work by typed provider and panel.
 *
 * @param runtimes prepared runtime work array.
 * @param count runtime work count.
 * @param provider typed provider identity.
 * @param panel_id panel id to find.
 * @return runtime work entry, or NULL when absent.
 */
const SceneWorkRuntime* _work_runtime_for_provider_panel(
    const SceneWorkRuntime* runtimes, uint32_t count, DvzSceneWorkProviderKey provider,
    const char* panel_id)
{
    ANN(runtimes);
    ANN(panel_id);

    for (uint32_t i = 0; i < count; i++)
    {
        const SceneWorkRuntime* runtime = &runtimes[i];
        if (runtime->provider == provider && runtime->render != NULL &&
            strcmp(runtime->render->u.render.panel_id, panel_id) == 0)
            return runtime;
    }
    return NULL;
}



/**
 * Return the WBOIT accumulation runtime paired with one typed resolve pass.
 *
 * @param plan source FramePlan
 * @param runtimes prepared runtime work array
 * @param count runtime work count
 * @param resolve_render WBOIT resolve render node
 * @return paired accumulation runtime, or NULL when absent
 */
static const SceneWorkRuntime* _wboit_runtime_for_resolve(
    const DvzFramePlan* plan, const SceneWorkRuntime* runtimes, uint32_t count,
    const DvzFramePlanNode* resolve_render)
{
    ANN(plan);
    ANN(runtimes);
    ANN(resolve_render);
    const DvzFrameGraphPass* resolve_graph_pass = _graph_pass_for_render(plan, resolve_render);
    const DvzSceneResolvedPass* resolve = _graph_composition_pass(plan, resolve_graph_pass);
    if (resolve == NULL || resolve->provider != DVZ_SCENE_WORK_PROVIDER_WBOIT_RESOLVE)
        return NULL;
    for (uint32_t i = 0; i < count; i++)
    {
        const SceneWorkRuntime* runtime = &runtimes[i];
        if (runtime->provider != DVZ_SCENE_WORK_PROVIDER_WBOIT_ACCUMULATION ||
            runtime->render == NULL ||
            strcmp(runtime->render->u.render.panel_id, resolve_render->u.render.panel_id) != 0)
            continue;
        const DvzFrameGraphPass* graph_pass = _graph_pass_for_render(plan, runtime->render);
        const DvzSceneResolvedPass* accum = _graph_composition_pass(plan, graph_pass);
        if (accum != NULL && accum->ordinal == resolve->ordinal)
            return runtime;
    }
    return NULL;
}



/**
 * Return the depth-peel initialization runtime paired with one pass in the same technique
 * instance.
 *
 * @param plan source FramePlan
 * @param runtimes prepared runtime work array
 * @param count runtime work count
 * @param render depth-peel init, iteration, or composite render node
 * @return paired initialization runtime, or NULL when absent
 */
static const SceneWorkRuntime* _depth_peel_runtime_for_render(
    const DvzFramePlan* plan, const SceneWorkRuntime* runtimes, uint32_t count,
    const DvzFramePlanNode* render)
{
    ANN(plan);
    ANN(runtimes);
    ANN(render);
    const DvzFrameGraphPass* graph_pass = _graph_pass_for_render(plan, render);
    const DvzSceneResolvedPass* resolved = _graph_composition_pass(plan, graph_pass);
    if (resolved == NULL || (resolved->provider != DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT &&
                             resolved->provider != DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_ITERATION &&
                             resolved->provider != DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_COMPOSITE))
        return NULL;
    for (uint32_t i = 0; i < count; i++)
    {
        const SceneWorkRuntime* runtime = &runtimes[i];
        if (runtime->provider != DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT ||
            runtime->render == NULL)
            continue;
        const DvzFrameGraphPass* init_graph_pass = _graph_pass_for_render(plan, runtime->render);
        const DvzSceneResolvedPass* init = _graph_composition_pass(plan, init_graph_pass);
        if (init != NULL &&
            init->technique_instance_id.value == resolved->technique_instance_id.value)
            return runtime;
    }
    return NULL;
}



/**
 * Return the prepared draw batch for a render node.
 *
 * @param batches prepared render batches.
 * @param count number of prepared render batches.
 * @param render render node.
 * @return the matching batch, or NULL when no draws were prepared.
 */
const SceneRenderBatch* _render_batch_for_node(
    const SceneRenderBatch* batches, uint32_t count, const DvzFramePlanNode* render)
{
    ANN(render);
    for (uint32_t i = 0; i < count; i++)
    {
        if (batches[i].render == render)
            return &batches[i];
    }
    return NULL;
}



/**
 * Emit one graph-unordered plain render node with the requested role into the final color target.
 *
 * @param emitter persistent frame-plan emitter.
 * @param stream destination DRP2 command stream.
 * @param render render node not referenced by a frame-graph pass.
 * @param cfg frame-plan emission configuration.
 * @param encoder_id active command encoder id.
 * @param color_id final color target id.
 * @param clear_color final target clear color.
 * @param batch prepared draw batch for the render node.
 * @param pass_role render-pass role to emit.
 * @param clear_final whether the final target still needs its first clear.
 * @return whether the render commands were emitted.
 */
static bool _emitter_emit_graph_unordered_plain_render(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    const DvzFramePlanEmitConfig* cfg, uint64_t encoder_id, uint64_t color_id,
    const float clear_color[4], const SceneRenderBatch* batch,
    DvzFramePlanRenderPassRole pass_role, bool* clear_final)
{
    ANN(emitter);
    ANN(stream);
    ANN(render);
    ANN(batch);
    ANN(clear_final);

    if (pass_role != DVZ_FRAME_PLAN_RENDER_PASS_OPAQUE &&
        pass_role != DVZ_FRAME_PLAN_RENDER_PASS_TRANSPARENT_BLEND)
    {
        return true;
    }
    if (render->u.render.pass_role != pass_role)
    {
        return true;
    }

    if (_render_panel_raster_empty(render, cfg))
        return true;

    bool clear = *clear_final;
    uint64_t pass_id = _emitter_next_transient_id(emitter);
    _label_render_pass_contract(stream, pass_id, render);
    bool ok = true;

    if (render->u.render.pass_role == DVZ_FRAME_PLAN_RENDER_PASS_OPAQUE)
    {
        ok = _stream_begin_render_pass_panel_rect(
            stream, cfg, pass_id, encoder_id, color_id, clear_color, &render->u.render.desc, clear,
            clear);
    }
    else
    {
        clear = false;
        ok = _stream_begin_render_pass_panel_rect(
            stream, cfg, pass_id, encoder_id, color_id, clear_color, &render->u.render.desc, false,
            false);
    }

    bool needs_depth = _scene_render_needs_depth(emitter, render);
    if (ok && needs_depth)
    {
        ok = dvz_drp2_stream_begin_render_pass_set_depth(stream, 1.0f);
        if (ok && !clear)
            ok = dvz_drp2_stream_begin_render_pass_set_depth_ops(
                stream, DVZ_DRP2_ATTACHMENT_LOAD_CLEAR, DVZ_DRP2_ATTACHMENT_STORE_STORE);
    }

    SceneRenderStateCache scene_cache = {0};
    ok = ok &&
         _emitter_emit_render_multi_draws(
             stream, render, cfg, pass_id, batch->draws, batch->draw_count,
                _figure_raster_target(cfg), &scene_cache) &&
         dvz_drp2_stream_end_render_pass(stream, pass_id);

    if (ok)
        *clear_final = false;
    return ok;
}



/**
 * Emit graph-unordered plain render nodes with one pass role into the final color target.
 *
 * @param emitter persistent frame-plan emitter.
 * @param stream destination DRP2 command stream.
 * @param plan frame plan containing plain render nodes.
 * @param cfg frame-plan emission configuration.
 * @param encoder_id active command encoder id.
 * @param color_id final color target id.
 * @param clear_color final target clear color.
 * @param batches prepared draw batches.
 * @param batch_count number of prepared draw batches.
 * @param pass_role render-pass role to emit.
 * @param clear_final whether the final target still needs its first clear.
 * @return whether the render commands were emitted.
 */
static bool _emitter_emit_graph_unordered_plain_renders_for_role(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanEmitConfig* cfg, uint64_t encoder_id, uint64_t color_id,
    const float clear_color[4], const SceneRenderBatch* batches, uint32_t batch_count,
    DvzFramePlanRenderPassRole pass_role, bool* clear_final)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    ANN(batches);
    ANN(clear_final);

    bool ok = true;
    for (uint32_t i = 0; ok && i < plan->count; i++)
    {
        const DvzFramePlanNode* render = &plan->nodes[i];
        if (render->type != DVZ_FRAME_PLAN_NODE_RENDER || render->u.render.visual_count == 0)
            continue;
        if (_graph_pass_for_render(plan, render) != NULL)
            continue;

        const SceneRenderBatch* batch = _render_batch_for_node(batches, batch_count, render);
        if (batch == NULL)
            continue;
        ok = _emitter_emit_graph_unordered_plain_render(
            emitter, stream, render, cfg, encoder_id, color_id, clear_color, batch, pass_role,
            clear_final);
    }
    return ok;
}



/* Scene render path: one BeginRenderPass per panel, one Draw per visual inside it. */
bool _emitter_emit_render_multi(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* render, const DvzFramePlanNode* readback, bool clear,
    const DvzFramePlanEmitConfig* cfg, SceneRenderStateCache* cache, DvzDiagnosticReport* report)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    ANN(render);

    uint64_t scene_color_id = 0;
    uint64_t final_color_id = 0;
    if (!_render_pass_resolve_scene_color_target(
            emitter, stream, cfg, &scene_color_id, &final_color_id))
    {
        _diagnostic(report, "scene figure render color target resolution failed");
        return false;
    }

    uint64_t rb_id = 0;
    if (!_render_pass_resolve_readback_buffer(emitter, stream, readback, &rb_id))
    {
        _diagnostic(report, "scene figure render readback buffer resolution failed");
        return false;
    }

    bool ok = true;

    uint64_t encoder_id = 0;
    uint64_t render_pass_id = 0;
    uint64_t command_buffer_id = 0;
    uint64_t submission_id = 0;
    _render_pass_next_ids(
        emitter, &encoder_id, &render_pass_id, &command_buffer_id, &submission_id);

    float cr = cfg ? cfg->clear_color[0] : 0.0f;
    float cg = cfg ? cfg->clear_color[1] : 0.0f;
    float cb = cfg ? cfg->clear_color[2] : 0.0f;
    float ca = cfg ? cfg->clear_color[3] : 1.0f;
    bool needs_depth = _scene_render_needs_depth(emitter, render);
    const DvzFrameGraphPass* graph_pass = NULL;
    uint64_t graph_depth_id = 0;
    if (!_graph_resolve_render_depth(
            emitter, stream, plan, render, cfg, &graph_pass, &graph_depth_id))
        return false;
    uint64_t sampled_depth_id =
        graph_pass != NULL && graph_pass->has_depth_attachment &&
                graph_pass->depth_attachment.access == DVZ_FRAME_GRAPH_ATTACHMENT_ACCESS_READ
            ? graph_depth_id
            : 0;
    bool pass_has_depth_attachment =
        graph_pass != NULL && graph_pass->has_depth_attachment && graph_depth_id != 0;
    if (!pass_has_depth_attachment && needs_depth && graph_depth_id == 0)
        pass_has_depth_attachment = true;

    uint32_t draw_count = 0;
    uint32_t pass_sample_count = _graph_render_pass_sample_count(emitter, plan, graph_pass);
    uint32_t color_target_formats[DVZ_DRP2_MAX_COLOR_ATTACHMENTS] = {0};
    uint32_t color_target_count =
        _render_pass_color_target_formats(plan, graph_pass, cfg, color_target_formats);
    if (color_target_count == 0)
        return false;
    SceneDrawPacket* draws =
        (SceneDrawPacket*)dvz_calloc(DVZ_SCENE_MAX_RENDER_VISUALS, sizeof(*draws));
    if (draws == NULL)
        return false;
    const DvzSceneResolvedPass* resolved = _graph_composition_pass(plan, graph_pass);
    DvzSceneWorkProviderKey provider =
        resolved != NULL ? resolved->provider : DVZ_SCENE_WORK_PROVIDER_OPAQUE;
    const DvzSceneRasterTarget raster_target = _figure_raster_target(cfg);
    SceneSampledOrigins sampled_origins = {0};
    if (sampled_depth_id != 0 &&
        !_sampled_resource_origin(
            plan, _graph_pass_depth_resource(plan, graph_pass), render, cfg, raster_target,
            sampled_origins.depth))
    {
        _diagnostic(report, "sampled depth placement is unsupported");
        dvz_free(draws);
        return false;
    }
    ok = _emitter_prepare_render_multi(
        emitter, stream, render, provider, cfg, raster_target, pass_has_depth_attachment, false,
        color_target_formats, color_target_count, sampled_depth_id, false, 0, 0, 0, 0, 0, 0,
        pass_sample_count, graph_pass != NULL && graph_pass->alpha_to_coverage,
        &sampled_origins, report, draws, &draw_count);
    if (!ok)
    {
        dvz_free(draws);
        return false;
    }

    ok = dvz_drp2_stream_begin_command_encoder(stream, encoder_id) &&
         dvz_drp2_stream_begin_render_pass_region_clear(
             stream, render_pass_id, encoder_id, scene_color_id, cr, cg, cb, ca, 0.0f, 0.0f, 1.0f,
             1.0f, clear);
    ok = ok && _stream_apply_graph_color_ops(stream, graph_pass, scene_color_id, NULL);
    ok = ok && _stream_apply_graph_depth(stream, graph_pass, graph_depth_id);
    _label_render_pass_contract(stream, render_pass_id, render);
    if (ok && needs_depth && graph_depth_id == 0)
    {
        ok = dvz_drp2_stream_begin_render_pass_set_depth(stream, 1.0f);
        if (ok && !clear)
            ok = dvz_drp2_stream_begin_render_pass_set_depth_ops(
                stream, DVZ_DRP2_ATTACHMENT_LOAD_CLEAR, DVZ_DRP2_ATTACHMENT_STORE_STORE);
    }
    ok = ok &&
         _emitter_emit_render_multi_draws(
             stream, render, cfg, render_pass_id, draws, draw_count,
             _figure_raster_target(cfg), cache) &&
         dvz_drp2_stream_end_render_pass(stream, render_pass_id);
    ok = ok && _render_pass_emit_final_encode(
                   emitter, stream, cfg, encoder_id, scene_color_id, final_color_id);
    ok = ok && _render_pass_copy_finish_submit(
                   stream, encoder_id, command_buffer_id, submission_id, final_color_id, rb_id,
                   readback);
    dvz_free(draws);
    return ok;
}



/**
 * Emit all scene render nodes inside one figure-wide render pass.
 *
 * @param emitter the persistent emitter
 * @param stream the DRP2 command stream
 * @param plan the FramePlan
 * @param readback the optional readback copy node
 * @param cfg the emission config
 * @param needs_depth whether the figure pass needs a transient depth attachment
 * @return whether the commands were emitted
 */
bool _emitter_emit_scene_figure_renders(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg, bool needs_depth,
    DvzDiagnosticReport* report)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);

    uint64_t scene_color_id = 0;
    uint64_t final_color_id = 0;
    if (!_render_pass_resolve_scene_color_target(
            emitter, stream, cfg, &scene_color_id, &final_color_id))
        return false;

    uint64_t rb_id = 0;
    if (!_render_pass_resolve_readback_buffer(emitter, stream, readback, &rb_id))
        return false;

    bool ok = true;

    uint64_t encoder_id = 0;
    uint64_t render_pass_id = 0;
    uint64_t command_buffer_id = 0;
    uint64_t submission_id = 0;
    _render_pass_next_ids(
        emitter, &encoder_id, &render_pass_id, &command_buffer_id, &submission_id);

    float cr = cfg ? cfg->clear_color[0] : 0.0f;
    float cg = cfg ? cfg->clear_color[1] : 0.0f;
    float cb = cfg ? cfg->clear_color[2] : 0.0f;
    float ca = cfg ? cfg->clear_color[3] : 1.0f;

    SceneRenderBatch* batches =
        (SceneRenderBatch*)dvz_calloc(plan->count, sizeof(SceneRenderBatch));
    if (batches == NULL)
        return false;
    uint32_t batch_count = 0;
    const uint32_t scene_color_format = _render_pass_scene_color_target_format(cfg);
    for (uint32_t i = 0; ok && i < plan->count; i++)
    {
        const DvzFramePlanNode* render = &plan->nodes[i];
        if (render->type != DVZ_FRAME_PLAN_NODE_RENDER || render->u.render.visual_count == 0)
            continue;
        SceneRenderBatch* batch = &batches[batch_count];
        batch->render = render;
        uint32_t report_start = dvz_diagnostic_report_count(report);
        ok = _emitter_prepare_render_multi(
            emitter, stream, render, DVZ_SCENE_WORK_PROVIDER_OPAQUE, cfg, _figure_raster_target(cfg), needs_depth,
            false, &scene_color_format, 1, 0, false, 0, 0, 0, 0, 0, 0, 1, false, NULL, report,
            batch->draws, &batch->draw_count);
        if (!ok && dvz_diagnostic_report_count(report) == report_start)
            _diagnostic(report, "scene figure render preparation failed");
        if (ok)
            batch_count++;
    }
    if (!ok || batch_count == 0)
    {
        if (ok && batch_count == 0)
            _diagnostic(report, "scene figure render prepared no draw batches");
        dvz_free(batches);
        return false;
    }

    ok = dvz_drp2_stream_begin_command_encoder(stream, encoder_id) &&
         dvz_drp2_stream_begin_render_pass_region_clear(
             stream, render_pass_id, encoder_id, scene_color_id, cr, cg, cb, ca, 0.0f, 0.0f, 1.0f,
             1.0f, true);
    if (!ok)
        _diagnostic(report, "scene figure render pass setup failed");
    if (ok && needs_depth)
        ok = dvz_drp2_stream_begin_render_pass_set_depth(stream, 1.0f);
    if (!ok)
        _diagnostic(report, "scene figure render depth attachment setup failed");

    SceneRenderStateCache scene_cache = {0};
    for (uint32_t i = 0; ok && i < batch_count; i++)
    {
        ok = _emitter_emit_render_multi_draws(
            stream, batches[i].render, cfg, render_pass_id, batches[i].draws,
            batches[i].draw_count, _figure_raster_target(cfg), &scene_cache);
        if (!ok)
            _diagnostic(report, "scene figure render draw emission failed");
    }

    ok = ok && dvz_drp2_stream_end_render_pass(stream, render_pass_id);
    if (!ok)
        _diagnostic(report, "scene figure render pass close failed");
    if (ok && !_render_pass_emit_final_encode(
                  emitter, stream, cfg, encoder_id, scene_color_id, final_color_id))
    {
        _diagnostic(report, "scene figure render final sRGB encode failed");
        ok = false;
    }
    if (ok &&
        !_render_pass_copy_finish_submit(
            stream, encoder_id, command_buffer_id, submission_id, final_color_id, rb_id, readback))
    {
        _diagnostic(report, "scene figure render copy/submit failed");
        ok = false;
    }
    dvz_free(batches);
    return ok;
}


/**
 * Return whether the plan contains graph-backed render passes.
 *
 * @param plan the FramePlan.
 * @return whether graph-backed scene render nodes are present.
 */
bool _plan_has_graph_render_passes(const DvzFramePlan* plan)
{
    ANN(plan);
    return dvz_frame_plan_graph_pass_count(plan) > 0;
}



/**
 * Emit scene render nodes with graph-backed technique passes.
 *
 * @param emitter the persistent emitter.
 * @param stream destination DRP2 command stream.
 * @param plan the FramePlan.
 * @param readback optional readback copy node.
 * @param cfg frame-plan emit configuration.
 * @param report diagnostic report receiving recoverable emission errors.
 * @return whether the commands were emitted.
 */
bool _emitter_emit_scene_graph_renders(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg,
    DvzDiagnosticReport* report)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);

    uint64_t scene_color_id = 0;
    uint64_t final_color_id = 0;
    if (!_render_pass_resolve_scene_color_target(
            emitter, stream, cfg, &scene_color_id, &final_color_id))
        return false;

    uint64_t rb_id = 0;
    if (!_render_pass_resolve_readback_buffer(emitter, stream, readback, &rb_id))
        return false;

    SceneGraphRuntimeTargets graph_targets = {0};
    SceneRenderBatch* batches =
        (SceneRenderBatch*)dvz_calloc(plan->count, sizeof(SceneRenderBatch));
    SceneWorkRuntime* work_runtimes =
        (SceneWorkRuntime*)dvz_calloc(plan->count, sizeof(SceneWorkRuntime));
    if (batches == NULL || work_runtimes == NULL)
    {
        dvz_free(work_runtimes);
        dvz_free(batches);
        return false;
    }

    bool ok = true;
    uint32_t batch_count = 0;
    uint32_t work_runtime_count = 0;
    for (uint32_t i = 0; ok && i < plan->count; i++)
    {
        const DvzFramePlanNode* render = &plan->nodes[i];
        if (render->type != DVZ_FRAME_PLAN_NODE_RENDER || _render_panel_raster_empty(render, cfg))
            continue;
        const DvzFrameGraphPass* render_graph_pass = _graph_pass_for_render(plan, render);
        const DvzSceneResolvedPass* resolved = _graph_composition_pass(plan, render_graph_pass);
        DvzSceneWorkProviderKey provider =
            resolved != NULL ? resolved->provider : DVZ_SCENE_WORK_PROVIDER_NONE;
        if (provider == DVZ_SCENE_WORK_PROVIDER_SURFACE_RESOLVE ||
            provider == DVZ_SCENE_WORK_PROVIDER_GTAO ||
            provider == DVZ_SCENE_WORK_PROVIDER_GTAO_DENOISE ||
            provider == DVZ_SCENE_WORK_PROVIDER_GTAO_VISIBILITY_PRESENTATION ||
            provider == DVZ_SCENE_WORK_PROVIDER_EDL ||
            provider == DVZ_SCENE_WORK_PROVIDER_WBOIT_RESOLVE ||
            provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_COMPOSITE ||
            provider == DVZ_SCENE_WORK_PROVIDER_PRESENTATION)
        {
            if (provider == DVZ_SCENE_WORK_PROVIDER_SURFACE_RESOLVE)
            {
                ok = _emitter_prepare_surface_resolve_targets(
                    emitter, stream, plan, render, cfg, &graph_targets,
                    &work_runtimes[work_runtime_count]);
                if (ok)
                    work_runtime_count++;
            }
            else if (provider == DVZ_SCENE_WORK_PROVIDER_GTAO)
            {
                ok = _emitter_prepare_gtao_targets(
                    emitter, stream, plan, render, cfg, &graph_targets,
                    &work_runtimes[work_runtime_count]);
                if (ok)
                    work_runtime_count++;
            }
            else if (provider == DVZ_SCENE_WORK_PROVIDER_EDL)
            {
                ok = _emitter_prepare_edl_targets(
                    emitter, stream, plan, render, cfg, &graph_targets,
                    &work_runtimes[work_runtime_count]);
                if (ok)
                    work_runtime_count++;
                else
                    _diagnostic(report, "failed to prepare typed EDL targets");
            }
            else if (provider == DVZ_SCENE_WORK_PROVIDER_PRESENTATION)
            {
                ok = _emitter_prepare_presentation_targets(
                    emitter, stream, plan, render, cfg, &graph_targets,
                    &work_runtimes[work_runtime_count]);
                if (ok)
                    work_runtime_count++;
            }
            continue;
        }

        uint64_t render_graph_depth_id = 0;
        ok = _graph_resolve_render_depth(
            emitter, stream, plan, render, cfg, &render_graph_pass, &render_graph_depth_id);
        if (!ok)
            break;
        bool pass_has_depth_attachment = render_graph_pass != NULL &&
                                         render_graph_pass->has_depth_attachment &&
                                         render_graph_depth_id != 0;
        bool depth_peel_render = provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT ||
                                 provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_ITERATION;
        bool transient_depth_allowed = provider != DVZ_SCENE_WORK_PROVIDER_WBOIT_ACCUMULATION;
        if (!depth_peel_render && transient_depth_allowed && !pass_has_depth_attachment &&
            _scene_render_needs_depth(emitter, render))
            pass_has_depth_attachment = true;
        uint64_t sampled_depth_id = 0;
        // Depth sampled by WBOIT, peel, or a read-only depth attachment is this pass's own depth.
        const DvzFrameGraphResource* sampled_depth_resource =
            _graph_pass_depth_resource(plan, render_graph_pass);
        if (render_graph_pass != NULL && render_graph_pass->has_depth_attachment &&
            render_graph_pass->depth_attachment.access == DVZ_FRAME_GRAPH_ATTACHMENT_ACCESS_READ)
            sampled_depth_id = render_graph_depth_id;
        uint64_t depth_peel_sampled_bgl_id = 0;
        uint64_t depth_peel_sampled_bg_id = 0;
        uint64_t depth_peel_dummy_bg_id = 0;
        if (provider == DVZ_SCENE_WORK_PROVIDER_WBOIT_ACCUMULATION)
        {
            ok = _emitter_prepare_wboit_targets(
                emitter, stream, plan, render, scene_color_id, cfg, &graph_targets,
                &work_runtimes[work_runtime_count]);
            if (ok)
            {
                sampled_depth_id = work_runtimes[work_runtime_count].depth_id;
                work_runtime_count++;
            }
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT)
        {
            ok = _emitter_prepare_depth_peel_targets(
                emitter, stream, plan, render, scene_color_id, cfg, &graph_targets,
                &work_runtimes[work_runtime_count]);
            if (ok)
            {
                if (render_graph_pass != NULL && render_graph_pass->has_depth_attachment &&
                    render_graph_pass->depth_attachment.access ==
                        DVZ_FRAME_GRAPH_ATTACHMENT_ACCESS_READ)
                    sampled_depth_id = work_runtimes[work_runtime_count].depth_id;
                work_runtime_count++;
            }
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_ITERATION)
        {
            const SceneWorkRuntime* targets =
                _depth_peel_runtime_for_render(plan, work_runtimes, work_runtime_count, render);
            if (targets != NULL && render_graph_pass != NULL &&
                render_graph_pass->has_depth_attachment &&
                render_graph_pass->depth_attachment.access ==
                    DVZ_FRAME_GRAPH_ATTACHMENT_ACCESS_READ)
                sampled_depth_id = targets->depth_id;
            if (targets != NULL && render_graph_pass != NULL)
            {
                depth_peel_sampled_bgl_id = targets->iter_bgl_id;
                depth_peel_dummy_bg_id = targets->dummy_bg_id;
                const DvzSceneResolvedPass* iteration_work =
                    _graph_composition_pass(plan, render_graph_pass);
                if (iteration_work != NULL &&
                    iteration_work->provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_ITERATION &&
                    iteration_work->work_index < DVZ_SCENE_DEPTH_PEEL_ITERATIONS)
                {
                    depth_peel_sampled_bg_id = targets->iter_bg_ids[iteration_work->work_index];
                }
            }
        }
        bool sampled_depth_is_volume_occlusion = false;
        uint64_t volume_occlusion_depth_id = 0;
        ok = _graph_resolve_volume_occlusion_read(
            emitter, stream, plan, cfg, render_graph_pass, &volume_occlusion_depth_id);
        if (!ok)
            break;
        if (volume_occlusion_depth_id != 0)
        {
            sampled_depth_id = volume_occlusion_depth_id;
            sampled_depth_is_volume_occlusion = true;
            ok = _graph_typed_product_read_resource(
                plan, render_graph_pass, DVZ_RENDER_PRODUCT_VOLUME_FIRST_HIT_DEPTH,
                &sampled_depth_resource);
            if (!ok)
                break;
        }
        uint64_t scene_occlusion_depth_id = 0;
        ok = _graph_resolve_scene_occlusion_read(
            emitter, stream, plan, cfg, render_graph_pass, &scene_occlusion_depth_id);
        if (!ok)
            break;
        const DvzSceneRasterTarget raster_target =
            _scene_frame_plan_raster_target(plan, render_graph_pass, render, cfg);
        SceneSampledOrigins sampled_origins = {0};
        sampled_origins.consumer_key = _sampled_consumer_key(raster_target, render_graph_pass);
        const bool has_visuals = render->u.render.visual_count > 0;
        if (has_visuals && sampled_depth_id != 0)
            ok = _sampled_resource_origin(
                plan, sampled_depth_resource, render, cfg, raster_target, sampled_origins.depth);
        if (ok && has_visuals && scene_occlusion_depth_id != 0)
        {
            const DvzFrameGraphResource* scene_occlusion_resource = NULL;
            ok = _graph_typed_product_read_resource(
                     plan, render_graph_pass, DVZ_RENDER_PRODUCT_SCENE_OCCLUSION_DEPTH,
                     &scene_occlusion_resource) &&
                 _sampled_resource_origin(
                     plan, scene_occlusion_resource, render, cfg, raster_target,
                     sampled_origins.scene_occlusion);
        }
        if (!ok)
        {
            _diagnostic(report, "sampled product placement is unsupported");
            break;
        }
        uint64_t ambient_visibility_bgl_id = 0;
        uint64_t ambient_visibility_bg_id = 0;
        uint64_t ambient_dummy_bg_id = 0;
        if (has_visuals &&
            _graph_composition_pass_reads_product_kind(
                plan, render_graph_pass, DVZ_RENDER_PRODUCT_AMBIENT_VISIBILITY))
        {
            const SceneWorkRuntime* ambient = _work_runtime_for_provider_panel(
                work_runtimes, work_runtime_count, DVZ_SCENE_WORK_PROVIDER_GTAO,
                render->u.render.panel_id);
            if (ambient == NULL || ambient->ambient_bgl_id == 0)
            {
                _diagnostic(report, "typed ambient visibility runtime is unavailable");
                ok = false;
                break;
            }
            // The material reads the visibility product through this consumer's own O - C.
            const DvzFrameGraphResource* ambient_resource = NULL;
            float ambient_origin[2] = {0};
            if (!_graph_typed_product_read_resource(
                    plan, render_graph_pass, DVZ_RENDER_PRODUCT_AMBIENT_VISIBILITY,
                    &ambient_resource) ||
                !_sampled_resource_origin(
                    plan, ambient_resource != NULL ? ambient_resource : ambient->visibility_resource,
                    render, cfg, raster_target, ambient_origin) ||
                !_emitter_resolve_ambient_visibility_bind_group(
                    emitter, stream, ambient, ambient_origin, sampled_origins.consumer_key,
                    &ambient_visibility_bg_id))
            {
                _diagnostic(report, "ambient visibility placement is unsupported");
                ok = false;
                break;
            }
            ambient_visibility_bgl_id = ambient->ambient_bgl_id;
            ambient_dummy_bg_id = ambient->dummy_bg_id;
        }

        if (render->u.render.visual_count > 0)
        {
            SceneRenderBatch* batch = &batches[batch_count];
            batch->render = render;
            uint32_t color_target_formats[DVZ_DRP2_MAX_COLOR_ATTACHMENTS] = {0};
            uint32_t color_target_count = _render_pass_color_target_formats(
                plan, render_graph_pass, cfg, color_target_formats);
            ok = color_target_count > 0 &&
                 _emitter_prepare_render_multi(
                     emitter, stream, render, provider, cfg, raster_target,
                     pass_has_depth_attachment, false, color_target_formats, color_target_count,
                     sampled_depth_id, sampled_depth_is_volume_occlusion, scene_occlusion_depth_id,
                     ambient_visibility_bgl_id, ambient_visibility_bg_id,
                     depth_peel_sampled_bgl_id, depth_peel_sampled_bg_id,
                     depth_peel_dummy_bg_id != 0 ? depth_peel_dummy_bg_id : ambient_dummy_bg_id,
                     _graph_render_pass_sample_count(emitter, plan, render_graph_pass),
                     render_graph_pass != NULL && render_graph_pass->alpha_to_coverage,
                     &sampled_origins, report, batch->draws, &batch->draw_count);
            if (ok)
                batch_count++;
            else
            {
                char message[96];
                dvz_snprintf(
                    message, sizeof(message),
                    "failed to prepare scene render batch for provider %d", (int)provider);
                _diagnostic(report, message);
            }
        }
    }
    if (!ok)
    {
        _graph_runtime_targets_destroy(&graph_targets);
        dvz_free(work_runtimes);
        dvz_free(batches);
        return false;
    }

    uint64_t encoder_id = _emitter_next_transient_id(emitter);

    float cr = cfg ? cfg->clear_color[0] : 0.0f;
    float cg = cfg ? cfg->clear_color[1] : 0.0f;
    float cb = cfg ? cfg->clear_color[2] : 0.0f;
    float ca = cfg ? cfg->clear_color[3] : 1.0f;
    bool clear_final = true;
    bool presentation_emitted = false;
    const bool transparent_output =
        cfg != NULL && (cfg->flags & DVZ_FRAME_PLAN_EMIT_TRANSPARENT) != 0;
    SceneRenderStateCache scene_cache = {0};

    ok = dvz_drp2_stream_begin_command_encoder(stream, encoder_id);
    bool use_graph_order = dvz_frame_plan_graph_pass_count(plan) > 0;
    uint32_t order_count = use_graph_order ? dvz_frame_plan_graph_pass_count(plan) : plan->count;
    float clear_color[4] = {cr, cg, cb, ca};
    bool unordered_plain_opaque_emitted = false;
    for (uint32_t i = 0; ok && i < order_count; i++)
    {
        const DvzFrameGraphPass* ordered_graph_pass =
            use_graph_order ? dvz_frame_plan_graph_pass_get(plan, i) : NULL;
        const DvzFramePlanNode* render =
            use_graph_order ? _graph_render_for_pass(plan, ordered_graph_pass) : &plan->nodes[i];
        if (render == NULL || render->type != DVZ_FRAME_PLAN_NODE_RENDER ||
            _render_panel_raster_empty(render, cfg))
            continue;
        const DvzSceneResolvedPass* resolved = _graph_composition_pass(plan, ordered_graph_pass);
        DvzSceneWorkProviderKey provider =
            resolved != NULL ? resolved->provider : DVZ_SCENE_WORK_PROVIDER_NONE;

        if (use_graph_order && !unordered_plain_opaque_emitted &&
            (provider == DVZ_SCENE_WORK_PROVIDER_WBOIT_ACCUMULATION ||
             provider == DVZ_SCENE_WORK_PROVIDER_TRANSPARENT_BLEND ||
             provider == DVZ_SCENE_WORK_PROVIDER_WBOIT_RESOLVE ||
             provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT ||
             provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_ITERATION ||
             provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_COMPOSITE))
        {
            ok = _emitter_emit_graph_unordered_plain_renders_for_role(
                emitter, stream, plan, cfg, encoder_id, scene_color_id, clear_color, batches,
                batch_count, DVZ_FRAME_PLAN_RENDER_PASS_OPAQUE, &clear_final);
            unordered_plain_opaque_emitted = true;
            if (!ok)
                break;
        }

        if (provider == DVZ_SCENE_WORK_PROVIDER_SURFACE_CAPTURE)
        {
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            ok = _graph_prepare_render_color_targets(
                emitter, stream, plan, graph_pass, cfg, &graph_targets);
            uint64_t graph_depth_id = 0;
            if (ok && graph_pass != NULL && graph_pass->has_depth_attachment)
                ok = _graph_resolve_render_depth(
                    emitter, stream, plan, render, cfg, &graph_pass, &graph_depth_id);
            if (!ok)
                break;
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, 0);
            if (target_id == 0)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const SceneRenderBatch* batch = _render_batch_for_node(batches, batch_count, render);
            bool has_draws = batch != NULL;
            DvzPanelDesc render_rect = {0};
            const float fallback_clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            const float* surface_clear =
                graph_pass != NULL ? graph_pass->color_attachments[0].clear_color : fallback_clear;
            bool clear_surface = graph_pass == NULL || graph_pass->color_attachments[0].load_op ==
                                                           DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR;
            ok = _stream_begin_render_pass_graph_rect(
                stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                surface_clear, clear_surface, false, &render_rect);
            for (uint32_t attachment_idx = 1;
                 ok && graph_pass != NULL && attachment_idx < graph_pass->color_attachment_count;
                 attachment_idx++)
            {
                uint64_t attachment_id = _graph_color_attachment_texture_id(
                    graph_pass, attachment_idx, scene_color_id, &graph_targets, 0);
                const DvzFrameGraphAttachment* attachment =
                    &graph_pass->color_attachments[attachment_idx];
                bool clear_attachment =
                    attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR;
                ok = dvz_drp2_stream_begin_render_pass_add_color_attachment(
                    stream, attachment_id, attachment->clear_color[0], attachment->clear_color[1],
                    attachment->clear_color[2], attachment->clear_color[3], clear_attachment);
            }
            ok = ok &&
                 _stream_apply_graph_color_ops(stream, graph_pass, scene_color_id, &graph_targets);
            ok = ok && _stream_apply_graph_depth(stream, graph_pass, graph_depth_id);
            if (ok && has_draws)
            {
                scene_cache.pipeline_id = 0;
                scene_cache.bg_set0 = 0;
                ok = _emitter_emit_render_multi_draws(
                    stream, render, cfg, pass_id, batch->draws, batch->draw_count,
                    _scene_frame_plan_raster_target(plan, graph_pass, render, cfg),
                    &scene_cache);
            }
            ok = ok && dvz_drp2_stream_end_render_pass(stream, pass_id);
            scene_cache.pipeline_id = 0;
            scene_cache.bg_set0 = 0;
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_SURFACE_RESOLVE)
        {
            const SceneWorkRuntime* runtime =
                _work_runtime_for_render(work_runtimes, work_runtime_count, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            if (runtime == NULL || graph_pass == NULL || graph_pass->color_attachment_count != 3)
            {
                ok = false;
                break;
            }

            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, 0);
            if (target_id == 0)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphAttachment* first = &graph_pass->color_attachments[0];
            DvzPanelDesc render_rect = {0};
            ok = _stream_begin_render_pass_graph_rect(
                stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                first->clear_color, first->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR, false,
                &render_rect);
            for (uint32_t attachment_idx = 1; ok && attachment_idx < 3; attachment_idx++)
            {
                uint64_t attachment_id = _graph_color_attachment_texture_id(
                    graph_pass, attachment_idx, scene_color_id, &graph_targets, 0);
                const DvzFrameGraphAttachment* attachment =
                    &graph_pass->color_attachments[attachment_idx];
                if (attachment_id == 0)
                {
                    ok = false;
                    break;
                }
                ok = dvz_drp2_stream_begin_render_pass_add_color_attachment(
                    stream, attachment_id, attachment->clear_color[0], attachment->clear_color[1],
                    attachment->clear_color[2], attachment->clear_color[3],
                    attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR);
            }
            ok = ok &&
                 _stream_apply_graph_color_ops(
                     stream, graph_pass, scene_color_id, &graph_targets) &&
                 dvz_drp2_stream_set_viewport(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_scissor(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_pipeline(stream, pass_id, runtime->pipeline_id) &&
                 dvz_drp2_stream_set_bind_group(stream, pass_id, 0, runtime->bind_group_id) &&
                 dvz_drp2_stream_draw(stream, pass_id, 3, 1, 0, 0) &&
                 dvz_drp2_stream_end_render_pass(stream, pass_id);
        }
        else if (
            provider == DVZ_SCENE_WORK_PROVIDER_VOLUME_OCCLUSION ||
            provider == DVZ_SCENE_WORK_PROVIDER_SCENE_OCCLUSION)
        {
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            ok = _graph_prepare_render_color_targets(
                emitter, stream, plan, graph_pass, cfg, &graph_targets);
            if (!ok)
                break;
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, 0);
            if (target_id == 0)
            {
                ok = false;
                break;
            }
            uint64_t graph_depth_id = 0;
            if (graph_pass != NULL && graph_pass->has_depth_attachment)
            {
                if (!_graph_resolve_render_depth(
                        emitter, stream, plan, render, cfg, &graph_pass, &graph_depth_id))
                {
                    ok = false;
                    break;
                }
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const SceneRenderBatch* batch = _render_batch_for_node(batches, batch_count, render);
            bool has_draws = batch != NULL;
            bool scene_depth = provider == DVZ_SCENE_WORK_PROVIDER_SCENE_OCCLUSION;
            DvzPanelDesc render_rect = {0};
            const float occlusion_clear[4] = {
                scene_depth ? 1.0f : 0.0f, scene_depth ? 1.0f : 0.0f, scene_depth ? 1.0f : 0.0f,
                scene_depth ? 1.0f : 0.0f};
            ok = _stream_begin_render_pass_graph_rect(
                stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                occlusion_clear, true, false, &render_rect);
            ok = ok &&
                 _stream_apply_graph_color_ops(stream, graph_pass, scene_color_id, &graph_targets);
            ok = ok && _stream_apply_graph_depth(stream, graph_pass, graph_depth_id);
            if (ok && has_draws)
            {
                scene_cache.pipeline_id = 0;
                scene_cache.bg_set0 = 0;
                ok = _emitter_emit_render_multi_draws(
                    stream, render, cfg, pass_id, batch->draws, batch->draw_count,
                    _scene_frame_plan_raster_target(plan, graph_pass, render, cfg),
                    &scene_cache);
            }
            ok = ok && dvz_drp2_stream_end_render_pass(stream, pass_id);
            scene_cache.pipeline_id = 0;
            scene_cache.bg_set0 = 0;
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_OPAQUE)
        {
            const SceneWorkRuntime* targets = _work_runtime_for_provider_panel(
                work_runtimes, work_runtime_count, DVZ_SCENE_WORK_PROVIDER_WBOIT_ACCUMULATION,
                render->u.render.panel_id);
            const SceneWorkRuntime* depth_targets = _work_runtime_for_provider_panel(
                work_runtimes, work_runtime_count, DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT,
                render->u.render.panel_id);
            uint64_t graph_depth_id = targets != NULL         ? targets->depth_id
                                      : depth_targets != NULL ? depth_targets->depth_id
                                                              : 0;
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            ok = ok && _graph_prepare_render_color_targets(
                           emitter, stream, plan, graph_pass, cfg, &graph_targets);
            if (!ok)
                break;
            if (ok && graph_depth_id == 0 && graph_pass != NULL &&
                graph_pass->has_depth_attachment)
            {
                if (!_graph_resolve_render_depth(
                        emitter, stream, plan, render, cfg, &graph_pass, &graph_depth_id))
                {
                    ok = false;
                    break;
                }
            }
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, scene_color_id);
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const SceneRenderBatch* batch = _render_batch_for_node(batches, batch_count, render);
            bool has_draws = batch != NULL;
            DvzPanelDesc render_rect = {0};
            ok = ok && _stream_begin_render_pass_graph_rect(
                           stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                           clear_color, clear_final, clear_final, &render_rect);
            for (uint32_t attachment_idx = 1;
                 ok && graph_pass != NULL && attachment_idx < graph_pass->color_attachment_count;
                 attachment_idx++)
            {
                uint64_t attachment_id = _graph_color_attachment_texture_id(
                    graph_pass, attachment_idx, scene_color_id, &graph_targets, 0);
                const DvzFrameGraphAttachment* attachment =
                    &graph_pass->color_attachments[attachment_idx];
                ok = attachment_id != 0 &&
                     dvz_drp2_stream_begin_render_pass_add_color_attachment(
                         stream, attachment_id, attachment->clear_color[0],
                         attachment->clear_color[1], attachment->clear_color[2],
                         attachment->clear_color[3],
                         attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR);
            }
            ok = ok &&
                 _stream_apply_graph_color_ops(stream, graph_pass, scene_color_id, &graph_targets);
            if (ok && graph_depth_id != 0)
                ok = _stream_apply_graph_depth(stream, graph_pass, graph_depth_id);
            if (ok && has_draws && graph_depth_id == 0 &&
                _scene_render_needs_depth(emitter, render))
            {
                ok = dvz_drp2_stream_begin_render_pass_set_depth(stream, 1.0f);
                if (ok && !clear_final)
                    ok = dvz_drp2_stream_begin_render_pass_set_depth_ops(
                        stream, DVZ_DRP2_ATTACHMENT_LOAD_CLEAR, DVZ_DRP2_ATTACHMENT_STORE_STORE);
            }
            if (ok && has_draws)
            {
                scene_cache.pipeline_id = 0;
                scene_cache.bg_set0 = 0;
                ok = _emitter_emit_render_multi_draws(
                    stream, render, cfg, pass_id, batch->draws, batch->draw_count,
                    _scene_frame_plan_raster_target(plan, graph_pass, render, cfg),
                    &scene_cache);
            }
            ok = ok && dvz_drp2_stream_end_render_pass(stream, pass_id);
            scene_cache.pipeline_id = 0;
            scene_cache.bg_set0 = 0;
            clear_final = false;
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_WBOIT_ACCUMULATION)
        {
            const SceneWorkRuntime* targets =
                _work_runtime_for_render(work_runtimes, work_runtime_count, render);
            if (targets == NULL)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            uint64_t accum_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, targets->accum_id);
            uint64_t transmittance_id = _graph_color_attachment_texture_id(
                graph_pass, 1, scene_color_id, &graph_targets, targets->transmittance_id);
            if (graph_pass == NULL || graph_pass->color_attachment_count != 2 || accum_id == 0 ||
                transmittance_id == 0)
            {
                ok = false;
                break;
            }
            DvzPanelDesc render_rect = {0};
            const DvzFrameGraphAttachment* accum_attachment = &graph_pass->color_attachments[0];
            const DvzFrameGraphAttachment* transmittance_attachment =
                &graph_pass->color_attachments[1];
            ok = _stream_begin_render_pass_graph_rect(
                     stream, plan, graph_pass, render, cfg, pass_id, encoder_id, accum_id,
                     accum_attachment->clear_color,
                     accum_attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR, false,
                     &render_rect) &&
                 dvz_drp2_stream_begin_render_pass_add_color_attachment(
                     stream, transmittance_id, transmittance_attachment->clear_color[0],
                     transmittance_attachment->clear_color[1],
                     transmittance_attachment->clear_color[2],
                     transmittance_attachment->clear_color[3],
                     transmittance_attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR);
            ok = ok &&
                 _stream_apply_graph_color_ops(stream, graph_pass, scene_color_id, &graph_targets);
            ok = ok && _stream_apply_graph_depth(stream, graph_pass, targets->depth_id);
            const SceneRenderBatch* batch = _render_batch_for_node(batches, batch_count, render);
            bool has_draws = batch != NULL;
            if (ok && has_draws)
            {
                scene_cache.pipeline_id = 0;
                scene_cache.bg_set0 = 0;
                ok = _emitter_emit_render_multi_draws(
                    stream, render, cfg, pass_id, batch->draws, batch->draw_count,
                    _scene_frame_plan_raster_target(plan, graph_pass, render, cfg),
                    &scene_cache);
            }
            ok = ok && dvz_drp2_stream_end_render_pass(stream, pass_id);
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_TRANSPARENT_BLEND)
        {
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            ok = _graph_prepare_render_color_targets(
                emitter, stream, plan, graph_pass, cfg, &graph_targets);
            if (!ok)
                break;
            uint64_t graph_depth_id = 0;
            if (graph_pass != NULL && graph_pass->has_depth_attachment)
            {
                const DvzFrameGraphPass* depth_graph_pass = graph_pass;
                ok = _graph_resolve_render_depth(
                    emitter, stream, plan, render, cfg, &depth_graph_pass, &graph_depth_id);
                if (!ok)
                    break;
                graph_pass = depth_graph_pass;
            }
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, scene_color_id);
            const SceneRenderBatch* batch = _render_batch_for_node(batches, batch_count, render);
            bool has_draws = batch != NULL;
            DvzPanelDesc render_rect = {0};
            ok = _stream_begin_render_pass_graph_rect(
                stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id, clear_color,
                false, false, &render_rect);
            ok = ok &&
                 _stream_apply_graph_color_ops(stream, graph_pass, scene_color_id, &graph_targets);
            if (ok && graph_depth_id != 0)
                ok = _stream_apply_graph_depth(stream, graph_pass, graph_depth_id);
            else if (ok && has_draws && _scene_render_needs_depth(emitter, render))
                ok = dvz_drp2_stream_begin_render_pass_set_depth(stream, 1.0f);
            if (ok && has_draws)
            {
                scene_cache.pipeline_id = 0;
                scene_cache.bg_set0 = 0;
                ok = _emitter_emit_render_multi_draws(
                    stream, render, cfg, pass_id, batch->draws, batch->draw_count,
                    _scene_frame_plan_raster_target(plan, graph_pass, render, cfg),
                    &scene_cache);
            }
            ok = ok && dvz_drp2_stream_end_render_pass(stream, pass_id);
            clear_final = false;
        }
        else if (
            provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_INIT ||
            provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_ITERATION)
        {
            const SceneWorkRuntime* targets =
                _depth_peel_runtime_for_render(plan, work_runtimes, work_runtime_count, render);
            if (targets == NULL)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            uint64_t first_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, scene_color_id);
            uint64_t second_id = _graph_color_attachment_texture_id(
                graph_pass, 1, scene_color_id, &graph_targets, scene_color_id);
            uint64_t third_id = _graph_color_attachment_texture_id(
                graph_pass, 2, scene_color_id, &graph_targets, scene_color_id);
            if (graph_pass == NULL || graph_pass->color_attachment_count != 3 || first_id == 0 ||
                second_id == 0 || third_id == 0)
            {
                ok = false;
                break;
            }
            DvzPanelDesc render_rect = {0};
            const DvzFrameGraphAttachment* first_attachment = &graph_pass->color_attachments[0];
            const DvzFrameGraphAttachment* second_attachment = &graph_pass->color_attachments[1];
            const DvzFrameGraphAttachment* third_attachment = &graph_pass->color_attachments[2];
            ok = _stream_begin_render_pass_graph_rect(
                     stream, plan, graph_pass, render, cfg, pass_id, encoder_id, first_id,
                     first_attachment->clear_color,
                     first_attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR, false,
                     &render_rect) &&
                 dvz_drp2_stream_begin_render_pass_add_color_attachment(
                     stream, second_id, second_attachment->clear_color[0],
                     second_attachment->clear_color[1], second_attachment->clear_color[2],
                     second_attachment->clear_color[3],
                     second_attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR) &&
                 dvz_drp2_stream_begin_render_pass_add_color_attachment(
                     stream, third_id, third_attachment->clear_color[0],
                     third_attachment->clear_color[1], third_attachment->clear_color[2],
                     third_attachment->clear_color[3],
                     third_attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR);
            ok = ok &&
                 _stream_apply_graph_color_ops(stream, graph_pass, scene_color_id, &graph_targets);
            ok = ok && _stream_apply_graph_depth(stream, graph_pass, targets->depth_id);
            const SceneRenderBatch* batch = _render_batch_for_node(batches, batch_count, render);
            bool has_draws = batch != NULL;
            if (ok && has_draws)
            {
                scene_cache.pipeline_id = 0;
                scene_cache.bg_set0 = 0;
                ok = _emitter_emit_render_multi_draws(
                    stream, render, cfg, pass_id, batch->draws, batch->draw_count,
                    _scene_frame_plan_raster_target(plan, graph_pass, render, cfg),
                    &scene_cache);
            }
            ok = ok && dvz_drp2_stream_end_render_pass(stream, pass_id);
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_DEPTH_PEEL_COMPOSITE)
        {
            const SceneWorkRuntime* targets =
                _depth_peel_runtime_for_render(plan, work_runtimes, work_runtime_count, render);
            if (targets == NULL)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, scene_color_id);
            if (graph_pass == NULL || graph_pass->color_attachment_count != 1 || target_id == 0)
            {
                ok = false;
                break;
            }
            DvzPanelDesc render_rect = {0};
            const DvzFrameGraphAttachment* target_attachment = &graph_pass->color_attachments[0];
            ok = _stream_begin_render_pass_graph_rect(
                     stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                     target_attachment->clear_color,
                     target_attachment->load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR, false,
                     &render_rect) &&
                 _stream_apply_graph_color_ops(
                     stream, graph_pass, scene_color_id, &graph_targets) &&
                 dvz_drp2_stream_set_viewport(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_scissor(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_pipeline(stream, pass_id, targets->composite_pipeline_id) &&
                 dvz_drp2_stream_set_bind_group(stream, pass_id, 0, targets->composite_bg_id) &&
                 dvz_drp2_stream_draw(stream, pass_id, 3, 1, 0, 0) &&
                 dvz_drp2_stream_end_render_pass(stream, pass_id);
            clear_final = false;
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_GTAO)
        {
            const SceneWorkRuntime* targets = _work_runtime_for_provider_panel(
                work_runtimes, work_runtime_count, DVZ_SCENE_WORK_PROVIDER_GTAO,
                render->u.render.panel_id);
            if (targets == NULL)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, targets->raw_visibility_id);
            DvzPanelDesc render_rect = {0};
            const float visibility_clear[4] = {1, 1, 1, 1};
            ok = _stream_begin_render_pass_graph_rect(
                     stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                     visibility_clear, true, false, &render_rect) &&
                 _stream_apply_graph_color_ops(
                     stream, graph_pass, scene_color_id, &graph_targets) &&
                 dvz_drp2_stream_set_viewport(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_scissor(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_pipeline(stream, pass_id, targets->ao_pipeline_id) &&
                 dvz_drp2_stream_set_bind_group(stream, pass_id, 0, targets->ao_bg_id) &&
                 dvz_drp2_stream_draw(stream, pass_id, 3, 1, 0, 0) &&
                 dvz_drp2_stream_end_render_pass(stream, pass_id);
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_GTAO_DENOISE)
        {
            const SceneWorkRuntime* targets = _work_runtime_for_provider_panel(
                work_runtimes, work_runtime_count, DVZ_SCENE_WORK_PROVIDER_GTAO,
                render->u.render.panel_id);
            const DvzSceneResolvedPass* denoise_work = _graph_composition_pass(
                plan, ordered_graph_pass != NULL ? ordered_graph_pass
                                                 : _graph_pass_for_render(plan, render));
            const uint32_t axis = denoise_work != NULL ? denoise_work->work_index : UINT32_MAX;
            if (targets == NULL || axis > 1 || targets->denoise_pipeline_ids[axis] == 0 ||
                targets->denoise_bg_ids[axis] == 0)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            const uint64_t fallback_target =
                axis == 0 ? targets->denoise_intermediate_id : targets->denoised_visibility_id;
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, fallback_target);
            DvzPanelDesc render_rect = {0};
            const float visibility_clear[4] = {1, 1, 1, 1};
            ok = _stream_begin_render_pass_graph_rect(
                     stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                     visibility_clear, true, false, &render_rect) &&
                 _stream_apply_graph_color_ops(
                     stream, graph_pass, scene_color_id, &graph_targets) &&
                 dvz_drp2_stream_set_viewport(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_scissor(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_pipeline(
                     stream, pass_id, targets->denoise_pipeline_ids[axis]) &&
                 dvz_drp2_stream_set_bind_group(
                     stream, pass_id, 0, targets->denoise_bg_ids[axis]) &&
                 dvz_drp2_stream_draw(stream, pass_id, 3, 1, 0, 0) &&
                 dvz_drp2_stream_end_render_pass(stream, pass_id);
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_GTAO_VISIBILITY_PRESENTATION)
        {
            const SceneWorkRuntime* targets = _work_runtime_for_provider_panel(
                work_runtimes, work_runtime_count, DVZ_SCENE_WORK_PROVIDER_GTAO,
                render->u.render.panel_id);
            if (targets == NULL)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, scene_color_id);
            // The presented target may be borrowed or another allocation: sample through O - C.
            const DvzSceneRasterTarget visibility_target =
                _scene_frame_plan_raster_target(plan, graph_pass, render, cfg);
            float visibility_origin[2] = {0};
            uint64_t visibility_bg_id = 0;
            if (!_sampled_resource_origin(
                    plan, targets->visibility_resource, render, cfg, visibility_target,
                    visibility_origin) ||
                !_emitter_resolve_ambient_visibility_bind_group(
                    emitter, stream, targets, visibility_origin,
                    _sampled_consumer_key(visibility_target, graph_pass), &visibility_bg_id))
            {
                _diagnostic(report, "ambient visibility presentation placement is unsupported");
                ok = false;
                break;
            }
            DvzPanelDesc render_rect = {0};
            const float composite_clear[4] = {0};
            ok = _stream_begin_render_pass_graph_rect(
                     stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                     composite_clear, false, false, &render_rect) &&
                 _stream_apply_graph_color_ops(
                     stream, graph_pass, scene_color_id, &graph_targets) &&
                 dvz_drp2_stream_set_viewport(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_scissor(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_pipeline(stream, pass_id, targets->composite_pipeline_id) &&
                 dvz_drp2_stream_set_bind_group(stream, pass_id, 0, visibility_bg_id) &&
                 dvz_drp2_stream_draw(stream, pass_id, 3, 1, 0, 0) &&
                 dvz_drp2_stream_end_render_pass(stream, pass_id);
            clear_final = false;
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_EDL)
        {
            const SceneWorkRuntime* runtime =
                _work_runtime_for_render(work_runtimes, work_runtime_count, render);
            if (runtime == NULL)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, scene_color_id);
            DvzPanelDesc render_rect = {0};
            const float edl_clear[4] = {cr, cg, cb, ca};
            ok = _stream_begin_render_pass_graph_rect(
                stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id, edl_clear,
                true, false, &render_rect);
            if (!ok)
                _diagnostic(report, "failed to begin typed EDL render pass");
            ok = ok &&
                 _stream_apply_graph_color_ops(stream, graph_pass, scene_color_id, &graph_targets);
            if (!ok)
                _diagnostic(report, "failed to apply typed EDL attachment operations");
            ok = ok &&
                 dvz_drp2_stream_set_viewport(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_scissor(
                     stream, pass_id, render_rect.x, render_rect.y, render_rect.width,
                     render_rect.height) &&
                 dvz_drp2_stream_set_pipeline(stream, pass_id, runtime->pipeline_id) &&
                 dvz_drp2_stream_set_bind_group(stream, pass_id, 0, runtime->bind_group_id) &&
                 dvz_drp2_stream_draw(stream, pass_id, 3, 1, 0, 0) &&
                 dvz_drp2_stream_end_render_pass(stream, pass_id);
            if (!ok)
                _diagnostic(report, "failed to emit typed EDL fullscreen draw");
            clear_final = false;
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_WBOIT_RESOLVE)
        {
            const SceneWorkRuntime* targets =
                _wboit_runtime_for_resolve(plan, work_runtimes, work_runtime_count, render);
            if (targets == NULL)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, scene_color_id, &graph_targets, scene_color_id);
            DvzPanelDesc render_rect = {0};
            const float resolve_clear[4] = {0};
            ok = _stream_begin_render_pass_graph_rect(
                     stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                     resolve_clear, false, false, &render_rect) &&
                 _stream_apply_graph_color_ops(
                     stream, graph_pass, scene_color_id, &graph_targets) &&
                 _emitter_emit_wboit_resolve(stream, render, &render_rect, pass_id, targets) &&
                 dvz_drp2_stream_end_render_pass(stream, pass_id);
        }
        else if (provider == DVZ_SCENE_WORK_PROVIDER_PRESENTATION)
        {
            const SceneWorkRuntime* runtime =
                _work_runtime_for_render(work_runtimes, work_runtime_count, render);
            if (runtime == NULL)
            {
                ok = false;
                break;
            }
            uint64_t pass_id = _emitter_next_transient_id(emitter);
            _label_render_pass_contract(stream, pass_id, render);
            const DvzFrameGraphPass* graph_pass = ordered_graph_pass != NULL
                                                      ? ordered_graph_pass
                                                      : _graph_pass_for_render(plan, render);
            // Transparent output keeps every panel in the associated working target until the
            // single final normalization; opaque output presents straight into the destination.
            const uint64_t presentation_target_id =
                transparent_output ? scene_color_id : final_color_id;
            uint64_t target_id = _graph_color_attachment_texture_id(
                graph_pass, 0, presentation_target_id, &graph_targets, presentation_target_id);
            bool clear_panel =
                graph_pass != NULL && graph_pass->color_attachment_count > 0 &&
                graph_pass->color_attachments[0].load_op == DVZ_FRAME_GRAPH_ATTACHMENT_LOAD_CLEAR;
            DvzPanelDesc render_rect = {0};
            ok = _stream_begin_render_pass_graph_rect(
                     stream, plan, graph_pass, render, cfg, pass_id, encoder_id, target_id,
                     clear_color, clear_panel, false, &render_rect) &&
                 _stream_apply_graph_color_ops(
                     stream, graph_pass, presentation_target_id, &graph_targets);
            // Draw only the content covered by both the source allocation and the destination;
            // the pass itself keeps the PANEL render area and its clear.
            const float* present = runtime->present_rect;
            if (ok && runtime->present_draw)
                ok = dvz_drp2_stream_set_viewport(
                         stream, pass_id, present[0], present[1], present[2], present[3]) &&
                     dvz_drp2_stream_set_scissor(
                         stream, pass_id, present[0], present[1], present[2], present[3]) &&
                     dvz_drp2_stream_set_pipeline(stream, pass_id, runtime->pipeline_id) &&
                     dvz_drp2_stream_set_bind_group(stream, pass_id, 0, runtime->bind_group_id) &&
                     dvz_drp2_stream_draw(stream, pass_id, 3, 1, 0, 0);
            ok = ok && dvz_drp2_stream_end_render_pass(stream, pass_id);
            clear_final = false;
            presentation_emitted = ok;
        }
        if (!ok)
        {
            char message[96];
            dvz_snprintf(
                message, sizeof(message), "failed to emit graph render provider %u",
                (uint32_t)provider);
            _diagnostic(report, message);
        }
    }

    if (ok && use_graph_order && !unordered_plain_opaque_emitted)
    {
        ok = _emitter_emit_graph_unordered_plain_renders_for_role(
            emitter, stream, plan, cfg, encoder_id, scene_color_id, clear_color, batches,
            batch_count, DVZ_FRAME_PLAN_RENDER_PASS_OPAQUE, &clear_final);
        unordered_plain_opaque_emitted = true;
    }
    if (ok && use_graph_order)
        ok = _emitter_emit_graph_unordered_plain_renders_for_role(
            emitter, stream, plan, cfg, encoder_id, scene_color_id, clear_color, batches,
            batch_count, DVZ_FRAME_PLAN_RENDER_PASS_TRANSPARENT_BLEND, &clear_final);

    // Empty panels must not suppress the figure's independently required initialization.
    if (ok && clear_final)
    {
        uint64_t clear_pass_id = _emitter_next_transient_id(emitter);
        ok = dvz_drp2_stream_begin_render_pass_region_clear(
                 stream, clear_pass_id, encoder_id, scene_color_id, cr, cg, cb, ca,
                 0, 0, 1, 1, true) &&
             dvz_drp2_stream_end_render_pass(stream, clear_pass_id);
        if (ok)
            clear_final = false;
    }

    uint64_t command_buffer_id = _emitter_next_transient_id(emitter);
    uint64_t submission_id = _emitter_next_transient_id(emitter);
    if (ok && (!presentation_emitted || transparent_output))
        ok = _render_pass_emit_final_encode(
            emitter, stream, cfg, encoder_id, scene_color_id, final_color_id);
    ok = ok && _render_pass_copy_finish_submit(
                   stream, encoder_id, command_buffer_id, submission_id, final_color_id, rb_id,
                   readback);
    _graph_runtime_targets_destroy(&graph_targets);
    dvz_free(work_runtimes);
    dvz_free(batches);
    return ok;
}



/**
 * Return whether two normalized panel rectangles overlap with positive area.
 *
 * @param a first panel rectangle.
 * @param b second panel rectangle.
 * @return whether the two rectangles overlap.
 */
static bool _panel_desc_overlaps(DvzPanelDesc a, DvzPanelDesc b)
{
    if (a.width <= 0.0f || a.height <= 0.0f || b.width <= 0.0f || b.height <= 0.0f)
        return false;

    const float ax1 = a.x + a.width;
    const float ay1 = a.y + a.height;
    const float bx1 = b.x + b.width;
    const float by1 = b.y + b.height;
    return a.x < bx1 && b.x < ax1 && a.y < by1 && b.y < ay1;
}



/**
 * Return whether plain scene render batching would mix overlapping depth-tested panels.
 *
 * @param emitter persistent frame-plan emitter.
 * @param plan FramePlan containing plain render nodes.
 * @param cfg frame-plan emit configuration.
 * @return whether overlapping depth-tested panels require separate render passes.
 */
static bool _plain_scene_depth_panels_overlap(
    DvzFramePlanEmitter* emitter, const DvzFramePlan* plan, const DvzFramePlanEmitConfig* cfg)
{
    ANN(emitter);
    ANN(plan);

    if (cfg == NULL || cfg->shader_format != DVZ_SCENE_SHADER_FORMAT_GLSL)
        return false;

    DvzPanelDesc depth_descs[DVZ_SCENE_MAX_PANELS] = {0};
    uint32_t depth_desc_count = 0;
    for (uint32_t i = 0; i < plan->count; i++)
    {
        const DvzFramePlanNode* render = &plan->nodes[i];
        if (render->type != DVZ_FRAME_PLAN_NODE_RENDER || render->u.render.visual_count == 0)
            continue;
        if (!_scene_render_visual_has_position_resource(emitter, render, 0))
            continue;
        if (!_scene_render_needs_depth(emitter, render))
            continue;

        for (uint32_t j = 0; j < depth_desc_count; j++)
        {
            if (_panel_desc_overlaps(depth_descs[j], render->u.render.desc))
                return true;
        }
        if (depth_desc_count < DVZ_SCENE_MAX_PANELS)
            depth_descs[depth_desc_count++] = render->u.render.desc;
    }
    return false;
}



/**
 * Emit all plain render nodes in a runtime-mode FramePlan.
 *
 * @param emitter the persistent emitter
 * @param stream the DRP2 command stream
 * @param plan the FramePlan
 * @param fallback_vertex_buffer_ids uploaded vertex buffer ids used when visual ids are generic
 * @param fallback_vertex_buffer_count number of fallback vertex buffer ids
 * @param readback the optional readback copy node
 * @param cfg the emission config
 * @return whether all render commands were emitted
 */
bool _emitter_emit_plain_renders(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan,
    const uint64_t* fallback_vertex_buffer_ids, uint32_t fallback_vertex_buffer_count,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg,
    DvzDiagnosticReport* report)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);

    if (_plan_has_graph_render_passes(plan))
    {
        bool graph_ok =
            _emitter_emit_scene_graph_renders(emitter, stream, plan, readback, cfg, report);
        return graph_ok;
    }

    uint32_t render_node_count = 0;
    uint32_t scene_render_node_count = 0;
    bool any_scene_render_needs_depth = false;
    for (uint32_t i = 0; i < plan->count; i++)
    {
        const DvzFramePlanNode* render = &plan->nodes[i];
        if (render->type != DVZ_FRAME_PLAN_NODE_RENDER)
            continue;
        render_node_count++;
        if (render->u.render.visual_count > 0)
        {
            if (_scene_render_visual_has_position_resource(emitter, render, 0))
            {
                scene_render_node_count++;
                any_scene_render_needs_depth =
                    any_scene_render_needs_depth || _scene_render_needs_depth(emitter, render);
            }
        }
    }
    bool depth_panels_overlap = _plain_scene_depth_panels_overlap(emitter, plan, cfg);
    if (render_node_count == 0)
        _diagnostic(report, "plain render path found no render nodes");
    if (dvz_frame_plan_graph_pass_count(plan) == 0 && render_node_count > 0 &&
        render_node_count == scene_render_node_count && !depth_panels_overlap)
    {
        bool scene_ok = _emitter_emit_scene_figure_renders(
            emitter, stream, plan, readback, cfg, any_scene_render_needs_depth, report);
        return scene_ok;
    }
    bool ok = true;
    uint32_t render_count = 0;
    SceneRenderStateCache scene_cache = {0};
    bool use_graph_order = dvz_frame_plan_graph_pass_count(plan) > 0;
    uint32_t order_count = use_graph_order ? dvz_frame_plan_graph_pass_count(plan) : plan->count;
    for (uint32_t i = 0; ok && i < order_count; i++)
    {
        const DvzFrameGraphPass* graph_pass =
            use_graph_order ? dvz_frame_plan_graph_pass_get(plan, i) : NULL;
        const DvzFramePlanNode* render =
            use_graph_order ? _graph_render_for_pass(plan, graph_pass) : &plan->nodes[i];
        if (render == NULL || render->type != DVZ_FRAME_PLAN_NODE_RENDER)
            continue;

        uint64_t vertex_buffer_ids[DVZ_SCENE_MAX_NODE_RESOURCES] = {0};
        uint32_t vertex_buffer_count = 0;

        /* Retained scene render nodes skip flat resolution; fixture visuals may also carry
         * position metadata, but they do not identify a visual family. */
        bool is_scene_node = false;
        if (render->u.render.visual_count > 0)
        {
            const DvzFramePlanVisualMeta* meta = &render->u.render.visual_metadata[0];
            is_scene_node =
                meta->has_metadata &&
                (meta->visual_type != 0 || meta->desc_kind != 0 || meta->has_draw_contract) &&
                _scene_render_visual_has_position_resource(emitter, render, 0);
        }

        if (!is_scene_node)
        {
            ok = _emitter_resolve_render_vertex_buffers(
                emitter, render, vertex_buffer_ids, &vertex_buffer_count);
            if (!ok && fallback_vertex_buffer_ids != NULL && fallback_vertex_buffer_count > 0)
            {
                ok = true;
                vertex_buffer_count = fallback_vertex_buffer_count;
                for (uint32_t j = 0; j < vertex_buffer_count; j++)
                    vertex_buffer_ids[j] = fallback_vertex_buffer_ids[j];
            }
        }

        if (ok)
        {
            scene_cache.pipeline_id = 0;
            scene_cache.bg_set0 = 0;
            ok = _emitter_emit_render_compat(
                emitter, stream, plan, render, vertex_buffer_ids, vertex_buffer_count,
                render_count == 0 ? readback : NULL, render_count == 0, cfg,
                is_scene_node ? &scene_cache : NULL, report);
        }
        render_count++;
    }
    if (render_count == 0)
        _diagnostic(report, "plain render path emitted no render nodes");
    bool final_ok = ok && render_count > 0;
    return final_ok;
}



/**
 * Emit runtime-mode clear-only render commands.
 *
 * @param emitter the persistent emitter
 * @param stream the DRP2 command stream
 * @param readback the optional readback copy node
 * @param cfg the emission config
 * @return whether the commands were emitted
 */
bool _emitter_emit_clear_only(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* clear_node,
    const DvzFramePlanNode* readback, bool clear, const DvzFramePlanEmitConfig* cfg)
{
    ANN(emitter);
    ANN(stream);
    ANN(clear_node);

    uint64_t scene_color_id = 0;
    uint64_t final_color_id = 0;
    if (!_render_pass_resolve_scene_color_target(
            emitter, stream, cfg, &scene_color_id, &final_color_id))
        return false;

    uint64_t rb_id = 0;
    if (!_render_pass_resolve_readback_buffer(emitter, stream, readback, &rb_id))
        return false;

    bool ok = true;

    uint64_t encoder_id = 0;
    uint64_t render_pass_id = 0;
    uint64_t command_buffer_id = 0;
    uint64_t submission_id = 0;
    _render_pass_next_ids(
        emitter, &encoder_id, &render_pass_id, &command_buffer_id, &submission_id);

    float cr = cfg ? cfg->clear_color[0] : 0.0f;
    float cg = cfg ? cfg->clear_color[1] : 0.0f;
    float cb = cfg ? cfg->clear_color[2] : 0.0f;
    float ca = cfg ? cfg->clear_color[3] : 1.0f;
    ok = dvz_drp2_stream_begin_command_encoder(stream, encoder_id) &&
         dvz_drp2_stream_begin_render_pass_region_clear(
             stream, render_pass_id, encoder_id, scene_color_id, cr, cg, cb, ca,
             clear_node->u.clear.desc.x, clear_node->u.clear.desc.y,
             clear_node->u.clear.desc.width, clear_node->u.clear.desc.height, clear) &&
         dvz_drp2_stream_end_render_pass(stream, render_pass_id);
    ok = ok && _render_pass_emit_final_encode(
                   emitter, stream, cfg, encoder_id, scene_color_id, final_color_id);
    ok = ok && _render_pass_copy_finish_submit(
                   stream, encoder_id, command_buffer_id, submission_id, final_color_id, rb_id,
                   readback);
    return ok;
}


/**
 * Emit runtime-mode compute pass followed by render commands.
 *
 * @param emitter the persistent emitter
 * @param stream the DRP2 command stream
 * @param compute the compute node
 * @param readback the optional readback copy node
 * @param cfg the emission config
 * @return whether the commands were emitted
 */
bool _emitter_emit_compute_assisted_render(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* compute,
    const DvzFramePlanNode* readback, const DvzFramePlanEmitConfig* cfg)
{
    ANN(emitter);
    ANN(stream);
    ANN(compute);
    if (emitter->resources.first_compute_input_id == 0 ||
        emitter->resources.first_compute_output_id == 0 ||
        emitter->resources.compute_buffer_size == 0)
        return false;

    bool ok = true;
    bool is_new = false;
    const char* fmt = _shader_format_tag(cfg);

    uint64_t bgl_stor_id = _obj_id(emitter, "_bgl_stor", &is_new);
    if (bgl_stor_id == 0)
        return false;
    if (is_new)
        ok = ok && dvz_drp2_stream_create_storage_bind_group_layout(stream, bgl_stor_id);

    char cs_key[16];
    dvz_snprintf(cs_key, sizeof(cs_key), "_cs%s", fmt);
    uint64_t cs_id = _obj_id(emitter, cs_key, &is_new);
    if (cs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader(
                       stream, cs_id, "COMPUTE", _compute_copy_wgsl(),
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_COMPUTE_COPY, false), cfg);

    char cpipe_key[32];
    dvz_snprintf(cpipe_key, sizeof(cpipe_key), "_cpipe%s_%" PRIu64, fmt, bgl_stor_id);
    uint64_t cpipe_id = _obj_id(emitter, cpipe_key, &is_new);
    if (cpipe_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && dvz_drp2_stream_create_compute_pipeline_with_bind_group_layout(
                       stream, cpipe_id, cs_id, bgl_stor_id);

    char bg_stor_key[64];
    dvz_snprintf(
        bg_stor_key, sizeof(bg_stor_key), "_bg_stor_%" PRIu64 "_%" PRIu64,
        emitter->resources.first_compute_input_id, emitter->resources.first_compute_output_id);
    uint64_t bg_stor_id = _obj_id(emitter, bg_stor_key, &is_new);
    if (bg_stor_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && dvz_drp2_stream_create_storage_bind_group(
                       stream, bg_stor_id, bgl_stor_id, emitter->resources.first_compute_input_id,
                       emitter->resources.first_compute_output_id,
                       emitter->resources.compute_buffer_size);

    char vs_key[16];
    dvz_snprintf(vs_key, sizeof(vs_key), "_vs%s", fmt);
    uint64_t vs_id = _obj_id(emitter, vs_key, &is_new);
    if (vs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader(
                       stream, vs_id, "VERTEX", _fixture_vertex_wgsl(),
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_FIXTURE, false), cfg);

    char fs_key[16];
    dvz_snprintf(fs_key, sizeof(fs_key), "_fs%s", fmt);
    uint64_t fs_id = _obj_id(emitter, fs_key, &is_new);
    if (fs_id == 0)
        return false;
    if (ok && is_new)
        ok = ok && _emit_shader(
                       stream, fs_id, "FRAGMENT", _fixture_fragment_wgsl(),
                       _builtin_shader_glsl(DVZ_SCENE_BUILTIN_SHADER_FIXTURE, true), cfg);

    char pipe_key[32];
    dvz_snprintf(pipe_key, sizeof(pipe_key), "_pipe1%s", fmt);
    uint64_t pipe_id = _obj_id(emitter, pipe_key, &is_new);
    if (pipe_id == 0)
        return false;
    if (ok && is_new)
    {
        DvzDrp2RenderPipelineDesc pipeline = dvz_drp2_render_pipeline_desc();
        pipeline.id = pipe_id;
        pipeline.vertex_shader_module_id = vs_id;
        pipeline.fragment_shader_module_id = fs_id;
        pipeline.vertex_buffer_slots = 1;
        ok = ok && dvz_drp2_stream_create_render_pipeline(stream, &pipeline);
    }

    uint64_t scene_color_id = 0;
    uint64_t final_color_id = 0;
    ok = ok && _render_pass_resolve_scene_color_target(
                   emitter, stream, cfg, &scene_color_id, &final_color_id);

    uint64_t rb_id = 0;
    ok = ok && _render_pass_resolve_readback_buffer(emitter, stream, readback, &rb_id);

    if (!ok)
        return false;

    uint64_t encoder_id = _emitter_next_transient_id(emitter);
    uint64_t compute_pass_id = _emitter_next_transient_id(emitter);
    uint64_t render_pass_id = _emitter_next_transient_id(emitter);
    uint64_t command_buffer_id = _emitter_next_transient_id(emitter);
    uint64_t submission_id = _emitter_next_transient_id(emitter);

    ok = dvz_drp2_stream_begin_command_encoder(stream, encoder_id) &&
         dvz_drp2_stream_begin_compute_pass(stream, compute_pass_id, encoder_id) &&
         dvz_drp2_stream_set_pipeline(stream, compute_pass_id, cpipe_id) &&
         dvz_drp2_stream_set_bind_group(stream, compute_pass_id, 0, bg_stor_id) &&
         dvz_drp2_stream_dispatch_workgroups(
             stream, compute_pass_id, compute->u.compute.dispatch[0],
             compute->u.compute.dispatch[1], compute->u.compute.dispatch[2]) &&
         dvz_drp2_stream_end_compute_pass(stream, compute_pass_id) &&
         dvz_drp2_stream_resource_barrier(
             stream, encoder_id, emitter->resources.first_compute_output_id, "COMPUTE",
             "STORAGE_WRITE", "VERTEX_INPUT", "VERTEX_READ", 0,
             emitter->resources.compute_buffer_size) &&
         dvz_drp2_stream_begin_render_pass_clear(
             stream, render_pass_id, encoder_id, scene_color_id, cfg ? cfg->clear_color[0] : 0.0f,
             cfg ? cfg->clear_color[1] : 0.0f, cfg ? cfg->clear_color[2] : 0.0f,
             cfg ? cfg->clear_color[3] : 1.0f) &&
         dvz_drp2_stream_set_pipeline(stream, render_pass_id, pipe_id) &&
         dvz_drp2_stream_set_vertex_buffer(
             stream, render_pass_id, 0, emitter->resources.first_compute_output_id, 0) &&
         dvz_drp2_stream_draw(stream, render_pass_id, 3, 1, 0, 0) &&
         dvz_drp2_stream_end_render_pass(stream, render_pass_id);
    ok = ok && _render_pass_emit_final_encode(
                   emitter, stream, cfg, encoder_id, scene_color_id, final_color_id);
    ok = ok && _render_pass_copy_finish_submit(
                   stream, encoder_id, command_buffer_id, submission_id, final_color_id, rb_id,
                   readback);
    return ok;
}
