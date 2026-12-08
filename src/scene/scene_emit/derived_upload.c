/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene visual derived upload emission                                                         */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdint.h>

#include <vulkan/vulkan_core.h>

#include "_assertions.h"
#include "_scene.h"
#include "scene_emit/internal.h"
#include "scene_emit/path_envelope.h"
#include "scene_emit/visual_lowering.h"
#include "image/upload_payload.h"
#include "stroke/derived_upload.h"
#include "path/line_mode.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Classify a failed family upload decision.
 *
 * @param visual the visual whose decision failed
 * @return SKIP_VISUAL when the current source is unusable, FAILED otherwise
 */
static DvzSceneDerivedUploadResult _scene_derived_upload_decision_failed(const DvzVisual* visual)
{
    ANN(visual);
    return _scene_visual_source_usable(visual) ? DVZ_SCENE_DERIVED_UPLOAD_FAILED
                                               : DVZ_SCENE_DERIVED_UPLOAD_SKIP_VISUAL;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Emit family-owned derived geometry uploads before the generic dense-attribute path.
 *
 * A derived payload that cannot be appended fails the emission, so the plan never draws a
 * stale or missing derived buffer. Path-stroke and thin-path payloads are staged only after
 * every payload of the visual was appended, as are the pulled stroke-quad payloads of segments
 * and straight vectors; a successful emission then commits them through
 * `_scene_commit_visual_family_derived_uploads()`.
 *
 * @param figure the figure
 * @param plan the destination frame plan
 * @param visual the visual
 * @param visual_index the scene visual index
 * @param out_skip_dense_attrs whether generic dense attr uploads should be skipped
 * @param out_finished_visual whether no later generic upload path should run for this visual
 * A family decision that fails is a SKIP_VISUAL only when the current retained source is
 * unusable (`_scene_visual_source_usable()`): such a visual is not drawn either. When the source
 * is usable, the failure is an allocation or append failure and the visual would otherwise be
 * drawn from stale buffers or from the other vector representation's resources, so the whole
 * emission fails. A required material upload failure fails the emission too.
 *
 * @return OK, SKIP_VISUAL when the current source cannot be lowered, or FAILED when a required
 *     payload of a usable source could not be built or appended
 */
DvzSceneDerivedUploadResult _scene_emit_visual_family_derived_uploads(
    const DvzFigure* figure, DvzFramePlan* plan, DvzVisual* visual, uint32_t visual_index,
    bool* out_skip_dense_attrs, bool* out_finished_visual)
{
    ANN(figure);
    ANN(plan);
    ANN(visual);
    ANN(out_skip_dense_attrs);
    ANN(out_finished_visual);
    *out_skip_dense_attrs = false;
    *out_finished_visual = false;

    DvzVisualLowering lowering = {0};
    if (!_scene_visual_lowering_resolve(visual, &lowering))
        return DVZ_SCENE_DERIVED_UPLOAD_OK;

    if (lowering.renderable_kind == DVZ_RENDERABLE_STROKE_QUAD &&
        lowering.stroke_quad_cache != NULL)
    {
        DvzVisualUploadPayload payloads[DVZ_VISUAL_UPLOAD_PAYLOAD_MAX] = {0};
        uint32_t payload_count = 0;
        if (!_stroke_quad_segment_derived_upload_payloads(
                visual, lowering.needs_vector_params_sync, payloads, &payload_count))
            return _scene_derived_upload_decision_failed(visual);
        if (payload_count > 0)
        {
            if (!_scene_emit_visual_buffer_payloads(
                    figure, plan, visual, visual_index, payloads, payload_count, 0))
                return DVZ_SCENE_DERIVED_UPLOAD_FAILED;
            // Every pending payload of the bundle is in the plan.
            _stroke_quad_upload_stage(visual);
        }
        *out_finished_visual = true;
        return _scene_emit_visual_material_upload(figure, plan, visual, visual_index)
                   ? DVZ_SCENE_DERIVED_UPLOAD_OK
                   : DVZ_SCENE_DERIVED_UPLOAD_FAILED;
    }

    if (lowering.renderable_kind == DVZ_RENDERABLE_PATH_STROKE)
    {
        // Representation first: an eligible ENVELOPE path allocates no expanded stroke
        // payload here. Its attachments resolve their views, and the figure builds the bundle
        // after planning only if one falls back to STROKED. The shared material still uploads.
        DvzPathStrokeNeed need = _scene_path_envelope_stroke_need(figure, visual);
        if (need == DVZ_PATH_STROKE_NEED_FAILED)
            return _scene_derived_upload_decision_failed(visual);
        if (need == DVZ_PATH_STROKE_NEED_DEFER)
        {
            if (!_scene_visual_source_usable(visual))
                return DVZ_SCENE_DERIVED_UPLOAD_SKIP_VISUAL;
            *out_finished_visual = true;
            return _scene_emit_visual_material_upload(figure, plan, visual, visual_index)
                       ? DVZ_SCENE_DERIVED_UPLOAD_OK
                       : DVZ_SCENE_DERIVED_UPLOAD_FAILED;
        }
        DvzVisualUploadPayload payloads[DVZ_VISUAL_UPLOAD_PAYLOAD_MAX] = {0};
        uint32_t payload_count = 0;
        if (!_path_stroke_derived_upload_payloads(
                visual, lowering.needs_vector_params_sync, _scene_visual_attrs_dirty(visual),
                payloads, &payload_count))
            return _scene_derived_upload_decision_failed(visual);
        if (payload_count > 0)
        {
            if (!_scene_emit_visual_buffer_payloads(
                    figure, plan, visual, visual_index, payloads, payload_count, 0))
                return DVZ_SCENE_DERIVED_UPLOAD_FAILED;
            // Every payload of the bundle is in the plan.
            _path_stroke_upload_stage(visual);
        }
        *out_finished_visual = true;
        return _scene_emit_visual_material_upload(figure, plan, visual, visual_index)
                   ? DVZ_SCENE_DERIVED_UPLOAD_OK
                   : DVZ_SCENE_DERIVED_UPLOAD_FAILED;
    }

    if (lowering.path_thin_cache != NULL)
    {
        // Thin paths reuse the dense position and color uploads; only the derived index is
        // emitted here.
        DvzVisualUploadPayload payloads[DVZ_VISUAL_UPLOAD_PAYLOAD_MAX] = {0};
        uint32_t payload_count = 0;
        if (!_path_thin_derived_upload_payloads(
                visual, _scene_visual_attrs_dirty(visual), payloads, &payload_count))
            return _scene_derived_upload_decision_failed(visual);
        if (payload_count > 0)
        {
            if (!_scene_emit_visual_buffer_payloads(
                    figure, plan, visual, visual_index, payloads, payload_count, 0))
                return DVZ_SCENE_DERIVED_UPLOAD_FAILED;
            _path_thin_upload_stage(visual);
        }
        return DVZ_SCENE_DERIVED_UPLOAD_OK;
    }

    bool handled_image_quads = false;
    DvzVisualUploadPayload image_payloads[DVZ_VISUAL_UPLOAD_PAYLOAD_MAX] = {0};
    uint32_t image_payload_count = 0;
    if (!_image_generated_quad_derived_upload_payloads(
            figure, visual, _scene_visual_attrs_dirty(visual), image_payloads,
            &image_payload_count, &handled_image_quads))
    {
        return _scene_derived_upload_decision_failed(visual);
    }
    if (handled_image_quads)
    {
        if (image_payload_count > 0)
        {
            if (!_scene_emit_visual_buffer_payloads(
                    figure, plan, visual, visual_index, image_payloads, image_payload_count,
                    DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST))
                return DVZ_SCENE_DERIVED_UPLOAD_FAILED;
            _image_generated_quad_upload_stage(visual);
        }
        *out_skip_dense_attrs = true;
    }
    return DVZ_SCENE_DERIVED_UPLOAD_OK;
}



/**
 * Commit the derived uploads that the emission attempt which just succeeded staged.
 *
 * The stroked-path bundle of paths and curved vectors and the pulled stroke-quad bundle of
 * segments and straight vectors are committed here; the thin index commits with the path
 * attachment status. Safe to call once per attachment.
 *
 * @param visual the emitted visual
 */
void _scene_commit_visual_family_derived_uploads(DvzVisual* visual)
{
    ANN(visual);
    _path_stroke_upload_commit(visual);
    _stroke_quad_upload_commit(visual);
    _image_generated_quad_upload_commit(visual);
}
