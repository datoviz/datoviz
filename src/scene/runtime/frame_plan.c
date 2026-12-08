/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene FramePlan runtime emission                                                             */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "frame_plan/frame_plan.h"
#include "frame_plan/emit.h"
#include "_frame_plan_runtime_internal.h"
#include "_frame_plan_runtime_upload.h"
#include "_render_pass.h"
#include "datoviz/drp2.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/scene.h"
#include "core/frame_artifact_internal.h"
#include "render_contract/render_contract.h"
#include "_visual_pipeline.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define DVZ_FRAME_PLAN_EMIT_CONFIG_KNOWN_FLAGS ((uint32_t)DVZ_FRAME_PLAN_EMIT_TRANSPARENT)



static bool _runtime_emit_config_validate(
    const DvzFramePlanEmitConfig* cfg, DvzDiagnosticReport* report)
{
    if (cfg == NULL)
    {
        _diagnostic(report, "missing DvzFramePlanEmitConfig");
        return false;
    }
    if (!DVZ_STRUCT_VALID(cfg, DvzFramePlanEmitConfig, DVZ_FRAME_PLAN_EMIT_CONFIG_KNOWN_FLAGS))
    {
        _diagnostic(report, "invalid DvzFramePlanEmitConfig ABI prologue");
        return false;
    }
    return true;
}




/**
 * Return whether an emission config requests transparent straight output.
 *
 * @param cfg the emission configuration
 * @return whether the transparent output flag is set
 */
static bool _runtime_emit_transparent(const DvzFramePlanEmitConfig* cfg)
{
    return cfg != NULL && (cfg->flags & DVZ_FRAME_PLAN_EMIT_TRANSPARENT) != 0;
}



/**
 * Check that scene and presentation color products declare the emitted association.
 *
 * Transparent output requires associated color products in the working encoding of the color
 * pipeline (linear, or sRGB-encoded for the legacy pipeline); opaque output rejects them.
 *
 * @param plan the FramePlan
 * @param cfg the emission configuration
 * @param report the diagnostic report
 * @return whether every color product matches the requested output policy
 */
static bool _runtime_emit_color_association_validate(
    const DvzFramePlan* plan, const DvzFramePlanEmitConfig* cfg, DvzDiagnosticReport* report)
{
    ANN(plan);
    const bool transparent = _runtime_emit_transparent(cfg);
    for (uint32_t i = 0; i < plan->product_count; i++)
    {
        const DvzRenderProductContract* product = &plan->products[i];
        if (product->kind != DVZ_RENDER_PRODUCT_SCENE_COLOR &&
            product->kind != DVZ_RENDER_PRODUCT_PRESENTATION_COLOR)
            continue;
        const bool associated = product->alpha == DVZ_RENDER_PRODUCT_ALPHA_PREMULTIPLIED;
        if (associated != transparent)
        {
            _diagnostic(
                report, transparent
                            ? "transparent output requires associated scene color products"
                            : "opaque output requires straight scene color products");
            return false;
        }
        // Legacy shaders keep sRGB-encoded RGB in the working target until the final decode.
        const DvzRenderProductEncoding expected =
            cfg != NULL && cfg->color_pipeline == DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND
                ? DVZ_RENDER_PRODUCT_ENCODING_SRGB_SCENE_COLOR
                : DVZ_RENDER_PRODUCT_ENCODING_LINEAR_SCENE_COLOR;
        if (associated && product->encoding != expected)
        {
            _diagnostic(
                report, "transparent output scene color encoding does not match the color "
                        "pipeline");
            return false;
        }
    }
    return true;
}



/**
 * Check that visual draws use the color convention of the requested output.
 *
 * Volume compositing writes associated color. In both outputs its blended source-over draws must
 * use ASSOCIATED_SOURCE, and no other visual may. Opaque output keeps unblended OPAQUE volume
 * draws, gives additive volume draws ASSOCIATED_ADDITIVE (no other visual may use it), and never
 * uses ASSOCIATED_OPAQUE. Transparent output blends every OPAQUE or MASK color draw source-over
 * with alpha 1 times coverage (ASSOCIATED_OPAQUE), gives every color volume draw
 * ASSOCIATED_SOURCE and rejects additive volume compositing, whose color does not attenuate the
 * page and so has no single-alpha source-over form. Unblended OPAQUE writes or segment coverage
 * with authored alpha would put straight color into the associated working target.
 * Alpha-to-coverage draws are rejected in transparent output because their alpha would both
 * select samples and blend.
 *
 * @param plan the FramePlan
 * @param cfg the emission configuration
 * @param report the diagnostic report
 * @return whether every draw matches the requested output policy
 */
static bool _runtime_emit_draw_association_validate(
    const DvzFramePlan* plan, const DvzFramePlanEmitConfig* cfg, DvzDiagnosticReport* report)
{
    ANN(plan);
    const bool transparent = _runtime_emit_transparent(cfg);
    for (uint32_t i = 0; i < plan->count; i++)
    {
        const DvzFramePlanNode* render = &plan->nodes[i];
        if (render->type != DVZ_FRAME_PLAN_NODE_RENDER || render->u.render.picking)
            continue;
        const DvzFrameGraphPass* graph_pass = _graph_pass_for_render(plan, render);
        const bool alpha_to_coverage = graph_pass != NULL && graph_pass->alpha_to_coverage;
        for (uint32_t j = 0; j < render->u.render.visual_count; j++)
        {
            const DvzFramePlanVisualMeta* meta = &render->u.render.visual_metadata[j];
            if (!meta->has_draw_contract)
                continue;
            const DvzSceneBlendPolicy policy = (DvzSceneBlendPolicy)meta->draw_blend_policy;
            const bool associated = policy == DVZ_SCENE_BLEND_POLICY_ASSOCIATED_OPAQUE;
            const bool associated_source = policy == DVZ_SCENE_BLEND_POLICY_ASSOCIATED_SOURCE;
            const bool associated_additive =
                policy == DVZ_SCENE_BLEND_POLICY_ASSOCIATED_ADDITIVE;
            const bool writes_associated = _draw_visual_writes_associated_color(meta);
            if (associated_source && !writes_associated)
            {
                _diagnostic(
                    report, "associated source blending requires a visual that writes "
                            "associated color");
                return false;
            }
            if (associated_additive && !writes_associated)
            {
                _diagnostic(
                    report, "associated additive blending requires a visual that writes "
                            "associated color");
                return false;
            }
            if (!transparent)
            {
                if (associated)
                {
                    _diagnostic(
                        report, "opaque output does not accept associated opaque draw contracts");
                    return false;
                }
                // Source-over with SRC_ALPHA would scale associated volume color twice.
                if (writes_associated && policy == DVZ_SCENE_BLEND_POLICY_SOURCE_OVER)
                {
                    _diagnostic(
                        report, "blended volume compositing requires associated source blending");
                    return false;
                }
                // Additive with SRC_ALPHA would also scale associated volume color twice.
                if (writes_associated && policy == DVZ_SCENE_BLEND_POLICY_ADDITIVE)
                {
                    _diagnostic(
                        report,
                        "additive volume compositing requires associated additive blending");
                    return false;
                }
                continue;
            }
            // A color fragment that already writes associated color must blend with ONE; any
            // other policy would apply its opacity twice or treat it as straight color.
            // Additive color, including ASSOCIATED_ADDITIVE, has no single-alpha source-over form
            // and stays rejected here. Depth-only and G-buffer passes have no blend policy and are
            // not color draws.
            if (writes_associated && policy != DVZ_SCENE_BLEND_POLICY_NONE && !associated_source)
            {
                _diagnostic(
                    report, "transparent output supports volume compositing only with OPAQUE or "
                            "BLENDED source-over alpha");
                return false;
            }
            // Authored additive color cannot be exported faithfully as straight source-over
            // RGBA for an arbitrary backdrop, whether the source color is straight or associated.
            // Internal OIT accumulation has its own policy.
            if (policy == DVZ_SCENE_BLEND_POLICY_ADDITIVE || associated_additive)
            {
                _diagnostic(report, "transparent output does not support additive color blending");
                return false;
            }
            if (policy == DVZ_SCENE_BLEND_POLICY_OPAQUE ||
                policy == DVZ_SCENE_BLEND_POLICY_SEGMENT_COVERAGE)
            {
                _diagnostic(
                    report, "transparent output requires associated opaque draw contracts");
                return false;
            }
            const bool coverage_kind = meta->desc_kind == DVZ_SCENE_VISUAL_DESC_SPHERE ||
                                       meta->desc_kind == DVZ_SCENE_VISUAL_DESC_POINT ||
                                       meta->desc_kind == DVZ_SCENE_VISUAL_DESC_PIXEL ||
                                       meta->desc_kind == DVZ_SCENE_VISUAL_DESC_MARKER;
            if (associated && alpha_to_coverage && coverage_kind)
            {
                _diagnostic(
                    report, "transparent output does not support MSAA alpha-to-coverage for "
                            "sphere, point, pixel or marker visuals; disable "
                            "DvzMsaaDesc.alpha_to_coverage");
                return false;
            }
        }
    }
    return true;
}



/**
 * Clear the whole transparent working target once before any panel work.
 *
 * Panel and region clears only cover their own rectangles. Margins, empty figures and
 * freshly resized working targets must still start from transparent black.
 *
 * @param emitter the candidate emitter
 * @param stream the destination stream
 * @param cfg the transparent emission configuration
 * @return whether the clear submission was emitted
 */
static bool _emitter_emit_transparent_working_clear(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanEmitConfig* cfg)
{
    ANN(emitter);
    ANN(stream);
    uint64_t scene_color_id = 0;
    uint64_t final_color_id = 0;
    if (!_render_pass_resolve_scene_color_target(
            emitter, stream, cfg, &scene_color_id, &final_color_id))
        return false;
    if (scene_color_id == 0 || scene_color_id == final_color_id)
        return false;

    uint64_t encoder_id = 0;
    uint64_t render_pass_id = 0;
    uint64_t command_buffer_id = 0;
    uint64_t submission_id = 0;
    _render_pass_next_ids(
        emitter, &encoder_id, &render_pass_id, &command_buffer_id, &submission_id);
    return dvz_drp2_stream_begin_command_encoder(stream, encoder_id) &&
           dvz_drp2_stream_begin_render_pass_region_clear(
               stream, render_pass_id, encoder_id, scene_color_id, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
               0.0f, 1.0f, 1.0f, true) &&
           dvz_drp2_stream_end_render_pass(stream, render_pass_id) &&
           _render_pass_copy_finish_submit(
               stream, encoder_id, command_buffer_id, submission_id, scene_color_id, 0, NULL);
}


/**
 * Emit explicit persistent-resource retirements and reclaim their converter entries.
 *
 * @param emitter the candidate emitter
 * @param stream the destination stream
 * @param plan the FramePlan
 * @return whether all known retirements were emitted
 */
static bool _emitter_emit_retirements(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlan* plan)
{
    ANN(emitter);
    ANN(stream);
    ANN(plan);
    for (uint32_t i = 0; i < plan->retirement_count; i++)
    {
        const DvzFramePlanRetirement* retirement = &plan->retirements[i];
        ResourceId* resource = _resource_find(&emitter->resources, retirement->resource_id);
        if (resource == NULL)
            continue;
        if (retirement->kind != DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER)
            return false;
        // Retiring a buffer must also retire cached compute descriptors that reference it.
        // The candidate table and destruction commands commit together; failed emission keeps
        // both old tables. Runtime destruction preserves outstanding submission generations.
        for (uint32_t oi = 0; oi < emitter->objects.count;)
        {
            ResourceId* object = &emitter->objects.resources[oi];
            bool depends = false;
            for (uint32_t bi = 0; bi < object->compute_buffer_count; bi++)
                depends |= object->compute_buffer_ids[bi] == resource->id;
            if (!depends)
            {
                oi++;
                continue;
            }
            char key[DVZ_SCENE_LABEL_SIZE];
            dvz_memcpy(key, sizeof(key), object->key, sizeof(object->key));
            if (!dvz_drp2_stream_destroy_bind_group(stream, object->id) ||
                !_resource_remove(&emitter->objects, key))
                return false;
        }
        if (!dvz_drp2_stream_destroy_buffer(stream, resource->id))
            return false;
        if (!_resource_remove(&emitter->resources, retirement->resource_id))
            return false;
    }
    return true;
}



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Emit a runtime-mode DRP2 command stream using an isolated emitter candidate.
 *
 * @param emitter the candidate emitter
 * @param plan the FramePlan
 * @param caps the capability snapshot
 * @param report the diagnostic report
 * @param cfg the emission configuration
 * @return an owned DRP2 command stream, or NULL on failure
 */
static DvzDrp2CommandStream* _frame_plan_emitter_emit_drp2_candidate(
    DvzFramePlanEmitter* emitter, const DvzFramePlan* plan, const DvzCapabilitySnapshot* caps,
    DvzDiagnosticReport* report, const DvzFramePlanEmitConfig* cfg)
{
    ANN(emitter);
    ANN(plan);
    if (!_runtime_emit_config_validate(cfg, report))
        return NULL;
    emitter->max_buffer_size = caps != NULL ? caps->max_buffer_size : 0;

    const DvzFramePlanNode* upload = _first_node_of_type(plan, DVZ_FRAME_PLAN_NODE_UPLOAD);
    const DvzFramePlanNode* compute = _first_node_of_type(plan, DVZ_FRAME_PLAN_NODE_COMPUTE);
    const DvzFramePlanNode* render = _first_node_of_type(plan, DVZ_FRAME_PLAN_NODE_RENDER);
    const DvzFramePlanNode* clear = _first_node_of_type(plan, DVZ_FRAME_PLAN_NODE_CLEAR);
    const DvzFramePlanNode* readback = _first_node_of_type(plan, DVZ_FRAME_PLAN_NODE_READBACK);
    bool scene_compute = compute != NULL && compute->u.compute.binding_count > 0;
    const DvzFramePlanNode* readback_copy = NULL;
    for (uint32_t i = 0; i < plan->count; i++)
    {
        if (plan->nodes[i].type == DVZ_FRAME_PLAN_NODE_COPY &&
            plan->nodes[i].u.copy.direction == DVZ_FRAME_PLAN_COPY_TEXTURE_TO_BUFFER)
        {
            readback_copy = &plan->nodes[i];
            break;
        }
    }
    bool clear_only = compute == NULL && clear != NULL && render == NULL;
    bool retained_visuals = false;
    for (uint32_t i = 0; i < plan->count; i++)
        if (plan->nodes[i].type == DVZ_FRAME_PLAN_NODE_RENDER &&
            plan->nodes[i].u.render.visual_count > 0)
            retained_visuals = true;
    bool retained_render =
        upload == NULL && (compute == NULL || scene_compute) && render != NULL &&
        (retained_visuals || plan->composition_count > 0);

    if ((!clear_only && !retained_render && upload == NULL) || (!clear_only && render == NULL))
    {
        _diagnostic(report, "runtime converter requires upload+render");
        return NULL;
    }
    if (compute != NULL)
    {
        if (compute->u.compute.write_count == 0)
        {
            _diagnostic(report, "runtime converter requires compute output");
            return NULL;
        }
    }
    if (readback != NULL && readback_copy == NULL)
    {
        _diagnostic(report, "runtime converter requires copy before readback");
        return NULL;
    }
    if (caps != NULL && !_validate_capabilities(plan, caps, cfg, report))
        return NULL;
    if (!_runtime_emit_color_association_validate(plan, cfg, report) ||
        !_runtime_emit_draw_association_validate(plan, cfg, report))
        return NULL;
    if (_runtime_emit_transparent(cfg) && caps != NULL && !caps->render_target_format_rgba16float)
    {
        _diagnostic(report, "transparent output requires rgba16float render targets");
        return NULL;
    }
    if (_runtime_emit_transparent(cfg) && caps != NULL && !caps->supports_color_blending)
    {
        // Every color draw blends source-over onto the associated working target.
        _diagnostic(report, "transparent output requires color blending support");
        return NULL;
    }
    if (_runtime_emit_transparent(cfg) && compute != NULL && !scene_compute)
    {
        _diagnostic(report, "transparent output does not support compute-assisted fixture renders");
        return NULL;
    }
    if (_runtime_emit_transparent(cfg) && !clear_only && !_plan_has_graph_render_passes(plan))
    {
        // The figure and per-node compatibility paths normalize per submission, and the
        // per-node path reads back after the first node. Only graph-backed passes and a lone
        // clear normalize once after the complete figure.
        _diagnostic(report, "transparent output requires graph-backed scene passes");
        return NULL;
    }
    emitter->max_color_sample_count =
        caps != NULL && caps->max_color_sample_count != 0 ? caps->max_color_sample_count : 16;
    emitter->max_depth_sample_count =
        caps != NULL && caps->max_depth_sample_count != 0 ? caps->max_depth_sample_count : 16;

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);

    bool ok = true;
    uint64_t fallback_vertex_buffer_ids[DVZ_SCENE_MAX_NODE_RESOURCES] = {0};
    uint32_t fallback_vertex_buffer_count = 0;
    if (!emitter->handshake_sent)
    {
        ok = dvz_drp2_stream_hello_renderer(stream, "scene-runtime") &&
             dvz_drp2_stream_renderer_hello_reply(stream, "datoviz-drp2-runtime");
        emitter->handshake_sent = ok;
    }

    if (compute != NULL && !scene_compute)
    {
        ok = _emitter_emit_compute_buffers(emitter, stream, upload, compute);
    }
    for (uint32_t i = 0; ok && (compute == NULL || scene_compute) && i < plan->count; i++)
    {
        if (plan->nodes[i].type == DVZ_FRAME_PLAN_NODE_UPLOAD)
        {
            uint64_t uploaded_id = 0;
            ok = _emitter_emit_upload(emitter, stream, &plan->nodes[i], &uploaded_id);
            bool texture_upload = plan->nodes[i].u.upload.texture_width > 0 &&
                                  plan->nodes[i].u.upload.texture_height > 0;
            if (ok && !texture_upload &&
                fallback_vertex_buffer_count < DVZ_SCENE_MAX_NODE_RESOURCES)
                fallback_vertex_buffer_ids[fallback_vertex_buffer_count++] = uploaded_id;
        }
    }

    for (uint32_t i = 0; ok && i < plan->count; i++)
    {
        if (plan->nodes[i].type == DVZ_FRAME_PLAN_NODE_COPY &&
            plan->nodes[i].u.copy.direction == DVZ_FRAME_PLAN_COPY_BUFFER_TO_TEXTURE)
            ok = _emitter_emit_buffer_to_texture_copy(emitter, stream, &plan->nodes[i]);
    }

    if (ok && scene_compute)
        ok = _emitter_emit_compute_passes(emitter, stream, plan, cfg, report);
    if (ok && _runtime_emit_transparent(cfg))
    {
        ok = _emitter_emit_transparent_working_clear(emitter, stream, cfg);
        if (!ok)
            _diagnostic(report, "failed to clear the transparent working target");
    }

    ok = ok &&
         (clear_only ? _emitter_emit_clear_only(emitter, stream, clear, readback_copy, true, cfg)
          : compute != NULL && !scene_compute
              ? _emitter_emit_compute_assisted_render(emitter, stream, compute, readback_copy, cfg)
              : _emitter_emit_plain_renders(
                    emitter, stream, plan, fallback_vertex_buffer_ids, fallback_vertex_buffer_count,
                    readback_copy, cfg, report));
    if (ok)
        ok = _emitter_emit_retirements(emitter, stream, plan);
    if (!ok)
    {
        _diagnostic(report, "failed to emit runtime DRP2 stream");
        dvz_drp2_stream_destroy(stream);
        return NULL;
    }
    _emitter_label_stream_ids(emitter, stream, cfg);
    if (!_scene_frame_plan_drp2_contracts_validate_ex(plan, stream, cfg, report))
    {
        _diagnostic(report, "emitted runtime DRP2 stream failed scene contract validation");
        dvz_drp2_stream_destroy(stream);
        return NULL;
    }
    return stream;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Emit a runtime-mode DRP2 command stream from a FramePlan transactionally.
 *
 * @param emitter the persistent emitter
 * @param plan the FramePlan
 * @param caps the capability snapshot
 * @param report the diagnostic report
 * @param cfg the emission configuration
 * @return an owned DRP2 command stream, or NULL on failure
 */
DvzDrp2CommandStream* dvz_frame_plan_emitter_emit_drp2(
    DvzFramePlanEmitter* emitter, const DvzFramePlan* plan, const DvzCapabilitySnapshot* caps,
    DvzDiagnosticReport* report, const DvzFramePlanEmitConfig* cfg)
{
    ANN(emitter);
    ANN(plan);

    DvzFramePlanEmitConfig transparent_config;
    if (cfg != NULL && (cfg->flags & DVZ_FRAME_PLAN_EMIT_TRANSPARENT) != 0)
    {
        // Transparent output always starts from transparent black, whatever the caller set.
        transparent_config = *cfg;
        dvz_memset(
            transparent_config.clear_color, sizeof(transparent_config.clear_color), 0,
            sizeof(transparent_config.clear_color));
        cfg = &transparent_config;
    }

    DvzFramePlanEmitter* candidate = (DvzFramePlanEmitter*)dvz_calloc(1, sizeof(*candidate));
    if (candidate == NULL)
    {
        _diagnostic(report, "failed to allocate runtime emitter candidate");
        return NULL;
    }
    if (!_emitter_state_clone(emitter, candidate))
    {
        _diagnostic(report, "failed to clone runtime emitter state");
        dvz_free(candidate);
        return NULL;
    }

    DvzDrp2CommandStream* stream =
        _frame_plan_emitter_emit_drp2_candidate(candidate, plan, caps, report, cfg);
    if (stream == NULL)
    {
        _emitter_state_discard(candidate);
        dvz_free(candidate);
        return NULL;
    }

    if (!_scene_freeze_stream_payloads(stream))
    {
        dvz_drp2_stream_destroy(stream);
        _emitter_state_discard(candidate);
        dvz_free(candidate);
        return NULL;
    }

    _emitter_state_commit(emitter, candidate);
    dvz_free(candidate);
    return stream;
}
