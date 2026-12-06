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



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define DVZ_FRAME_PLAN_EMIT_CONFIG_KNOWN_FLAGS 0u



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
        if (retirement->kind != DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER ||
            !dvz_drp2_stream_destroy_buffer(stream, resource->id))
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
    if (!_scene_frame_plan_drp2_contracts_validate(plan, stream, report))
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
