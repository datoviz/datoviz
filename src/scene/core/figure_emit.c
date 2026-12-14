/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene figure emission                                                                        */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "_assertions.h"
#include "_compat.h"
#include "frame_plan/frame_plan.h"
#include "frame_plan/emit.h"
#include "_log.h"
#include "scene_emit/scene_emit.h"
#include "_technique.h"
#include "datoviz/common/functions.h"
#include "datoviz/drp2/runtime.h"
#include "../../drp2/_stream.h"
#include "render_contract/render_contract.h"
#include "_scene.h"
#include "core/_scene_resource_key.h"
#include "core/raster_rect.h"
#include "annotation/prepare_internal.h"
#include "core/figure_emit_internal.h"
#include "core/panel_diagnostics.h"
#include "core/frame_artifact_internal.h"
#include "core/frame_trace_internal.h"
#include "domain/field_internal.h"
#include "plot/internal.h"
#include "_visual_internal.h"
#include "visuals/registry/registry.h"
#include "stroke/derived_upload.h"
#include "scene_emit/visual_lowering.h"
#include "scene_emit/path_envelope.h"
#include "path/envelope.h"
#include "path/auto.h"
#include "path/line_mode.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Function prototypes                                                                          */
/*************************************************************************************************/

static bool _scene_visual_dirty_material_emits_upload(const DvzVisual* visual);


static bool _scene_append_buffer_retirements(const DvzScene* scene, DvzFramePlan* plan)
{
    ANN(scene);
    ANN(plan);
    for (uint32_t i = 0; i < scene->buffer_retirement_count; i++)
    {
        const DvzSceneBufferRetirement* retirement = &scene->buffer_retirements[i];
        char resource_id[DVZ_SCENE_LABEL_SIZE] = {0};
        if (!_scene_resource_key_buffer(retirement->id, resource_id, sizeof(resource_id)) ||
            !_frame_plan_retire_resource(
                plan, resource_id, DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER,
                retirement->lifecycle_revision))
            return false;
    }
    return true;
}



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Normalize optional emit inputs to concrete stack-backed defaults.
 *
 * @param caps the optional capabilities pointer to normalize
 * @param default_caps the stack storage for default capabilities
 * @param report the optional diagnostic report pointer to normalize
 * @param local_report the stack storage for a local report
 * @param cfg the optional emit config pointer to normalize
 * @param default_cfg the stack storage for the default emit config
 */
static void _scene_emit_defaults(
    const DvzCapabilitySnapshot** caps, DvzCapabilitySnapshot* default_caps,
    DvzDiagnosticReport** report, DvzDiagnosticReport* local_report,
    const DvzFramePlanEmitConfig** cfg, DvzFramePlanEmitConfig* default_cfg)
{
    ANN(caps);
    ANN(default_caps);
    ANN(report);
    ANN(local_report);
    ANN(cfg);
    ANN(default_cfg);
    if (*caps == NULL)
    {
        *default_caps = dvz_capability_snapshot();
        *caps = default_caps;
    }
    *default_cfg = dvz_frame_plan_emit_config();
    if (*cfg == NULL)
        *cfg = default_cfg;
    if (*report == NULL)
    {
        dvz_diagnostic_report_init(local_report);
        *report = local_report;
    }
}



/**
 * Return whether one visual can contribute a drawable panel item.
 *
 * @param visual the visual
 * @return whether the visual is visible and has position data
 */
static bool _scene_emit_visual_drawable(const DvzVisual* visual)
{
    if (visual == NULL || !visual->visible || visual->type == DVZ_VISUAL_TYPE_TEXT)
        return false;
    const char* position_attr =
        visual->type == DVZ_VISUAL_TYPE_SEGMENT ? "position_start" : "position";
    int pos_idx = _attr_index(visual, position_attr);
    return pos_idx >= 0 && visual->attrs[pos_idx].item_count > 0;
}



/**
 * Validate per-panel transparency mode combinations before FramePlan emission.
 *
 * @param figure the figure
 * @param figure_id the stable emitted figure identifier
 * @param report the diagnostic report
 * @return whether transparency mode combinations are supported
 */
static bool _scene_figure_validate_transparency_modes(
    const DvzFigure* figure, const char* figure_id, DvzDiagnosticReport* report)
{
    ANN(figure);
    ANN(figure_id);
    bool ok = true;
    char panel_id[DVZ_SCENE_LABEL_SIZE];
    char message[DVZ_SCENE_DIAGNOSTIC_SIZE];
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        const DvzPanel* panel = &figure->panels[pi];
        bool has_wboit = false;
        bool has_depth_peel = false;
        uint32_t wboit_visual = UINT32_MAX;
        uint32_t depth_peel_visual = UINT32_MAX;
        for (uint32_t vi = 0; vi < panel->visual_count; vi++)
        {
            const DvzPanelAttach* attach = &panel->visuals[vi];
            const DvzVisual* visual = attach->visual;
            if (visual && visual->ops && visual->ops->validate_attach &&
                !visual->ops->validate_attach(panel, attach))
            {
                dvz_snprintf(message,sizeof(message),
                    "panel %u visual %llu: attachment is invalid for its immutable profile",pi,
                    (unsigned long long)visual->id);
                (void)dvz_diagnostic_report_add(report,message);
                ok = false;
                continue;
            }
            if (!_scene_emit_visual_drawable(visual))
                continue;
            const char* eligibility_error =
                _scene_attach_technique_eligibility_error(visual, attach);
            if (eligibility_error != NULL)
            {
                // Name the panel policy when it, not the visual, selected ordered paint.
                const bool source_order = attach->source_paint && !visual->paint;
                dvz_snprintf(
                    message, sizeof(message), "panel %u visual %llu (%s)%s: %s", pi,
                    (unsigned long long)visual->id,
                    dvz_visual_family_name(dvz_visual_family(visual)),
                    source_order ? " in SOURCE paint order" : "", eligibility_error);
                (void)dvz_diagnostic_report_add(report, message);
                ok = false;
                continue;
            }
            uint32_t visual_index = UINT32_MAX;
            (void)_figure_visual_index(figure, visual, &visual_index);
            if (_scene_alpha_mode_is_wboit(visual->alpha_mode))
            {
                has_wboit = true;
                if (wboit_visual == UINT32_MAX)
                    wboit_visual = visual_index;
            }
            if (_scene_alpha_mode_is_depth_peel(visual->alpha_mode))
            {
                has_depth_peel = true;
                if (depth_peel_visual == UINT32_MAX)
                    depth_peel_visual = visual_index;
            }
        }
        if (has_wboit && has_depth_peel)
        {
            dvz_snprintf(panel_id, sizeof(panel_id), "%s_p%u", figure_id, pi);
            dvz_snprintf(
                message, sizeof(message),
                "panel %s mixes WBOIT visual %u and depth-peel visual %u; mixed OIT "
                "composition is not specified",
                panel_id, wboit_visual, depth_peel_visual);
            (void)dvz_diagnostic_report_add(report, message);
            ok = false;
        }
    }
    return ok;
}


static void _figure_validation_report(DvzDiagnosticReport* report, const char* message)
{
    if (report != NULL && message != NULL)
        (void)dvz_diagnostic_report_add(report, message);
}


bool dvz_figure_validate(
    const DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report)
{
    bool ok = true;
    if (report != NULL)
        dvz_diagnostic_report_init(report);
    if (figure == NULL)
    {
        _figure_validation_report(report, "figure validation failed: figure is NULL");
        return false;
    }
    if (figure->scene == NULL)
    {
        _figure_validation_report(report, "figure validation failed: figure has no scene");
        ok = false;
    }
    if (figure->width == 0 || figure->height == 0)
    {
        _figure_validation_report(report, "figure validation failed: figure extent is zero");
        ok = false;
    }

    DvzCapabilitySnapshot default_caps;
    if (caps == NULL)
    {
        default_caps = dvz_capability_snapshot();
        caps = &default_caps;
    }
    if (!dvz_capability_snapshot_valid(caps))
    {
        _figure_validation_report(report, "figure validation failed: invalid capability snapshot");
        ok = false;
    }

    char message[DVZ_SCENE_DIAGNOSTIC_SIZE];
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        const DvzPanel* panel = &figure->panels[pi];
        if (panel->figure != figure)
        {
            dvz_snprintf(
                message, sizeof(message),
                "figure validation failed: panel %u does not point back to its figure", pi);
            _figure_validation_report(report, message);
            ok = false;
        }
        if (!_panel_desc_valid(panel->desc))
        {
            dvz_snprintf(
                message, sizeof(message),
                "figure validation failed: panel %u has an invalid descriptor", pi);
            _figure_validation_report(report, message);
            ok = false;
        }

        bool has_wboit = false;
        bool has_depth_peel = false;
        for (uint32_t vi = 0; vi < panel->visual_count; vi++)
        {
            const DvzVisual* visual = panel->visuals[vi].visual;
            if (visual == NULL)
            {
                dvz_snprintf(
                    message, sizeof(message),
                    "figure validation failed: panel %u visual attachment %u is NULL", pi, vi);
                _figure_validation_report(report, message);
                ok = false;
                continue;
            }
            if (visual->scene != figure->scene)
            {
                dvz_snprintf(
                    message, sizeof(message),
                    "figure validation failed: panel %u visual attachment %u belongs to another "
                    "scene",
                    pi, vi);
                _figure_validation_report(report, message);
                ok = false;
            }
            if (!dvz_visual_validate(visual, report))
                ok = false;
            if (!visual->visible)
                continue;
            has_wboit = has_wboit || visual->alpha_mode == DVZ_ALPHA_WBOIT;
            has_depth_peel = has_depth_peel || visual->alpha_mode == DVZ_ALPHA_DEPTH_PEEL;
        }
        if (has_wboit && has_depth_peel)
        {
            dvz_snprintf(
                message, sizeof(message),
                "figure validation failed: panel %u mixes WBOIT and depth-peeling transparency",
                pi);
            _figure_validation_report(report, message);
            ok = false;
        }
    }
    return ok;
}



/**
 * Clamp a requested sample count to a supported power-of-two sample count.
 *
 * @param sample_count requested sample count
 * @param max_sample_count maximum supported sample count
 * @return supported sample count
 */
static uint32_t _scene_lowered_sample_count(uint32_t sample_count, uint32_t max_sample_count)
{
    if (sample_count <= 1 || max_sample_count <= 1)
        return 1;
    if (sample_count >= 16 && max_sample_count >= 16)
        return 16;
    if (sample_count >= 8 && max_sample_count >= 8)
        return 8;
    if (sample_count >= 4 && max_sample_count >= 4)
        return 4;
    if (sample_count >= 2 && max_sample_count >= 2)
        return 2;
    return 1;
}



/**
 * Return the sample-count limit for one graph resource.
 *
 * @param resource the graph resource
 * @param caps the active capability snapshot
 * @return maximum supported sample count for the resource
 */
static uint32_t _scene_resource_sample_limit(
    const DvzFrameGraphResource* resource, const DvzCapabilitySnapshot* caps)
{
    ANN(resource);
    ANN(caps);
    uint32_t max_sample_count = 16;
    bool color = (resource->usage_flags & DVZ_FRAME_GRAPH_RESOURCE_USAGE_COLOR_ATTACHMENT) != 0;
    bool depth = (resource->usage_flags & DVZ_FRAME_GRAPH_RESOURCE_USAGE_DEPTH_ATTACHMENT) != 0;
    if (color || depth)
    {
        uint32_t color_max = caps->max_color_sample_count != 0 ? caps->max_color_sample_count : 1;
        uint32_t depth_max = caps->max_depth_sample_count != 0 ? caps->max_depth_sample_count : 1;
        max_sample_count = color_max < depth_max ? color_max : depth_max;
    }
    return max_sample_count != 0 ? max_sample_count : 1;
}



/**
 * Report capability fallbacks that the runtime emitter will apply.
 *
 * @param plan the emitted FramePlan
 * @param caps the active capability snapshot
 * @param report optional diagnostic report
 */
static void _scene_report_capability_fallbacks(
    const DvzFramePlan* plan, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report)
{
    if (plan == NULL || caps == NULL || report == NULL)
        return;

    for (uint32_t i = 0; i < dvz_frame_plan_graph_resource_count(plan); i++)
    {
        const DvzFrameGraphResource* resource = dvz_frame_plan_graph_resource_get(plan, i);
        if (resource == NULL)
            continue;
        uint32_t sample_count = resource->sample_count != 0 ? resource->sample_count : 1;
        if (sample_count <= 1)
            continue;
        uint32_t max_sample_count = _scene_resource_sample_limit(resource, caps);
        uint32_t lowered = _scene_lowered_sample_count(sample_count, max_sample_count);
        if (lowered >= sample_count)
            continue;

        char message[DVZ_SCENE_DIAGNOSTIC_SIZE];
        int ret = dvz_snprintf(
            message, sizeof(message),
            "scene capability fallback: graph resource '%s' sample count lowered from %u to %u",
            resource->id, sample_count, lowered);
        if (ret >= 0 && (size_t)ret < sizeof(message))
            (void)dvz_diagnostic_report_add(report, message);
        else
            (void)dvz_diagnostic_report_add(
                report, "scene capability fallback: sample count lowered");
    }
}



/**
 * Return whether one visual carries dirty state that should trigger a new emitted frame.
 *
 * @param visual the visual to inspect
 * @return whether rendering work is pending for this visual
 */
static bool _scene_visual_has_pending_render_work(
    const DvzVisual* visual, const DvzPanel* panel, const DvzPanelAttach* attach)
{
    if (visual == NULL || !visual->visible)
        return false;

    if (_scene_visual_dirty_material_emits_upload(visual) ||
        _visual_family_state(visual)->item_state_style_params_dirty ||
        _visual_family_state(visual)->texture.dirty)
        return true;
    if (
        visual->type == DVZ_VISUAL_TYPE_VOLUME &&
        _visual_family_state(visual)->volume_realized_version != _visual_family_state(visual)->volume.version)
    {
        return true;
    }
    if (
        visual->type == DVZ_VISUAL_TYPE_LABELS &&
        _visual_family_state(visual)->labels_realized_version != _visual_family_state(visual)->labels.version)
    {
        return true;
    }
    if (_visual_family_state(visual)->field != NULL && _visual_family_state(visual)->field->dirty)
        return true;
    if (_visual_family_state(visual)->buffer != NULL && _visual_family_state(visual)->buffer->dirty)
        return true;
    if (
        (visual->type == DVZ_VISUAL_TYPE_IMAGE || visual->type == DVZ_VISUAL_TYPE_MESH ||
         visual->type == DVZ_VISUAL_TYPE_LABELS) &&
        _visual_family_state(visual)->field_sampling_realized_version !=
            _visual_family_state(visual)->field_sampling_version)
    {
        return true;
    }
    if (_visual_family_state(visual)->segment.gpu.dirty ||
        _visual_family_state(visual)->image_gpu.dirty)
        return true;
    // A family with several representations reports only the one it draws.
    if (visual->type == DVZ_VISUAL_TYPE_PATH &&
        _path_line_uses_envelope(_visual_family_state(visual)->path.line.mode))
    {
        if (_path_envelope_attachment_pending(panel, attach))
            return true;
        const DvzPathState* path = &_visual_family_state(visual)->path;
        const DvzPathLineAttachStatus* entry =
            _path_line_status_find(&path->line, attach->attach_serial);
        if (entry != NULL && entry->has_committed &&
            entry->committed.effective == DVZ_PATH_LINE_STROKED &&
            (path->gpu.dirty ||
             (_path_stroke_upload_uncommitted(visual) && _scene_visual_source_usable(visual))))
            return true;
    }
    else if (visual->ops != NULL && visual->ops->derived_upload_pending != NULL)
    {
        if (visual->ops->derived_upload_pending(visual))
            return true;
    }
    else if (_visual_family_state(visual)->path.gpu.dirty)
    {
        return true;
    }
    // A pulled payload remains pending only for the currently drawn representation.
    // Curved vectors retain their inactive straight cache without drawing it. A dirty cache
    // requests one emission, whose decision settles it even for an unusable source. Uncommitted
    // payloads of a currently unusable source wait for a source edit, which is pending by itself.
    DvzVisualLowering lowering = {0};
    if (_scene_visual_lowering_resolve(visual, &lowering) &&
        lowering.renderable_kind == DVZ_RENDERABLE_STROKE_QUAD &&
        lowering.stroke_quad_cache != NULL &&
        (lowering.stroke_quad_cache->dirty ||
         (_stroke_quad_upload_uncommitted(visual) && _scene_visual_source_usable(visual))))
        return true;

    for (uint32_t i = 0; i < visual->attr_count; i++)
    {
        const DvzVisualAttr* attr = &visual->attrs[i];
        if (attr->dirty_item_count > 0)
            return true;
        if (attr->buffer != NULL && attr->buffer->dirty)
            return true;
    }
    return false;
}



/**
 * Return whether one visual has CPU-side data for an attribute.
 *
 * @param visual the visual to inspect
 * @param attr_name the attribute name
 * @return whether the attribute exists and has at least one item
 */
static bool _scene_visual_has_attr_data(const DvzVisual* visual, const char* attr_name)
{
    if (visual == NULL || attr_name == NULL)
        return false;

    int attr_idx = _attr_index(visual, attr_name);
    return attr_idx >= 0 && visual->attrs[attr_idx].data != NULL &&
           visual->attrs[attr_idx].item_count > 0;
}



/**
 * Return whether a dirty material payload is emitted for one visual family.
 *
 * Segments and stroked paths upload material params only with a usable source. While the current
 * source is unusable, their dirty params request no frame but stay dirty: the source edit that
 * makes them usable requests the frame that uploads them.
 *
 * @param visual the visual to inspect
 * @return whether material_params_dirty should trigger app rendering
 */
static bool _scene_visual_dirty_material_emits_upload(const DvzVisual* visual)
{
    if (visual == NULL || !_visual_family_state(visual)->material_params_dirty)
        return false;

    switch (visual->type)
    {
    case DVZ_VISUAL_TYPE_POINT:
    case DVZ_VISUAL_TYPE_PIXEL:
    case DVZ_VISUAL_TYPE_MARKER:
    case DVZ_VISUAL_TYPE_SPHERE:
        return true;
    case DVZ_VISUAL_TYPE_SEGMENT:
    case DVZ_VISUAL_TYPE_PATH:
        // A thin path uploads no material params: one emission settles the flag.
        return !_scene_visual_needs_material_params(visual) ||
               _scene_visual_source_usable(visual);
    case DVZ_VISUAL_TYPE_PRIMITIVE:
    case DVZ_VISUAL_TYPE_MESH:
        return _scene_visual_has_attr_data(visual, "normal");
    default:
        return false;
    }
}



/**
 * Return whether panel-owned adornments need realization before the next emitted frame.
 *
 * @param panel the panel to inspect
 * @return whether axis, text, or annotation work is pending
 */
static bool _scene_panel_has_pending_adornment_work(const DvzPanel* panel)
{
    if (panel == NULL)
        return false;

    for (uint32_t dim = 0; dim < 2; dim++)
    {
        const DvzAxis* axis = &panel->axes[dim];
        if (axis->panel == panel && axis->enabled && axis->dirty)
            return true;
        const DvzAxis* extra = panel->extra_axes[dim];
        if (extra != NULL && extra->panel == panel && extra->enabled && extra->dirty)
            return true;
    }

    const DvzScene* scene = panel->figure != NULL ? panel->figure->scene : NULL;
    if (scene == NULL)
        return false;

    for (uint32_t i = 0; i < scene->annotation_count; i++)
    {
        const DvzAnnotation* annotation = &scene->annotations[i];
        if (annotation->panel == panel && annotation->dirty_flags != DVZ_TEXT_DIRTY_NONE)
            return true;
    }
    for (uint32_t i = 0; i < scene->pinned_readout_count; i++)
    {
        const DvzPinnedReadout* readout = &scene->pinned_readouts[i];
        if (readout->panel == panel && readout->card.dirty)
            return true;
    }
    for (uint32_t i = 0; i < scene->selection_count; i++)
    {
        const DvzSelection* selection = &scene->selections[i];
        if (selection->card_panel == panel && selection->card.dirty)
            return true;
    }
    for (uint32_t i = 0; i < scene->overlay_card_count; i++)
    {
        const DvzOverlayCard* card = &scene->overlay_cards[i];
        if (card->active && card->panel == panel && card->card.dirty)
            return true;
    }
    for (uint32_t i = 0; i < scene->text_count; i++)
    {
        const DvzText* text = &scene->texts[i];
        if (text->panel == panel && text->dirty_flags != DVZ_TEXT_DIRTY_NONE)
            return true;
    }
    return false;
}



/**
 * Return whether one panel has visible dirty visuals attached.
 *
 * @param panel the panel to inspect
 * @return whether render work is pending for attached visuals
 */
static bool _scene_panel_has_pending_visual_work(const DvzPanel* panel)
{
    if (panel == NULL)
        return false;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzVisual* visual = panel->visuals[i].visual;
        if (visual != NULL && visual->visible)
        {
            uint32_t index = (uint32_t)(visual - visual->scene->visuals);
            const char* names[2] = {"state_index", "fragment_clip"};
            for (uint32_t slot = 0; slot < 2; slot++)
            {
                int ai = _attr_index(visual, names[slot]);
                if (ai >= 0 && visual->attrs[ai].data != NULL &&
                    (panel->figure->typed_attr_visual_ids[index] != visual->id ||
                     panel->figure->typed_attr_consumed[index][slot] != visual->attrs[ai].version))
                    return true;
            }
        }
        if (visual != NULL && visual->visible &&
            _visual_family_state(visual)->item_state_bank != NULL)
        {
            DvzItemStateBuffer* bank = _visual_family_state(visual)->item_state_bank;
            DvzSceneBuffer* buffers[2] = {bank->words, bank->style};
            for (uint32_t bi = 0; bi < 2; bi++)
            {
                uint32_t idx = (uint32_t)(buffers[bi] - visual->scene->buffers);
                if (panel->figure->item_state_consumed_ids[idx] != buffers[bi]->id ||
                    panel->figure->item_state_consumed[idx] != buffers[bi]->content_revision)
                    return true;
            }
        }
        if (_scene_visual_has_pending_render_work(visual, panel, &panel->visuals[i]))
            return true;
        if (visual != NULL && visual->type == DVZ_VISUAL_TYPE_TEXT)
        {
            uint64_t version = _visual_family_state(visual)->text.strings_version +
                               _visual_family_state(visual)->text.renderer_version;
            for (uint32_t ai = 0; ai < visual->attr_count; ai++)
                version += visual->attrs[ai].version;
            if (
                _visual_family_state(visual)->text.string_count > 0 &&
                _visual_family_state(visual)->text.strings != NULL &&
                _visual_family_state(visual)->text.realized_version != version)
            {
                return true;
            }
        }
    }
    return false;
}



/**
 * Return whether a panel currently needs its shared light payload.
 *
 * @param panel the panel to inspect
 * @return whether a visible material visual consumes panel lights
 */
static bool _scene_panel_needs_lights(const DvzPanel* panel)
{
    if (panel == NULL)
        return false;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzVisual* visual = panel->visuals[i].visual;
        if (visual != NULL && visual->visible && _scene_visual_needs_material_params(visual))
            return true;
    }
    return false;
}



/**
 * Stage attachment diagnostics after graph resources establish the actual draw domains, then
 * let each family plan its attachments' representation (the path envelope appends its uploads
 * and compute passes and rewrites its draws here).
 *
 * @param figure retained figure
 * @param plan finalized plan, extended by the families
 * @param cfg physical emission configuration
 * @return whether every retained attachment's draw facts could be staged
 */
static bool _scene_stage_attach_draw_facts(
    DvzFigure* figure, DvzFramePlan* plan, const DvzFramePlanEmitConfig* cfg)
{
    // Families may append upload and compute nodes while planning an attachment: nodes are
    // re-fetched by index and the appended ones are not render nodes.
    for (uint32_t ni = 0; ni < plan->count; ni++)
    {
        if (plan->nodes[ni].type != DVZ_FRAME_PLAN_NODE_RENDER)
            continue;
        for (uint32_t vi = 0; vi < plan->nodes[ni].u.render.visual_count; vi++)
        {
            const DvzFramePlanVisualMeta* meta = &plan->nodes[ni].u.render.visual_metadata[vi];
            if (meta->source_attach_serial == 0)
                continue;
            if (meta->visual_index >= figure->scene->visual_count)
                return false;
            const DvzVisual* visual = &figure->scene->visuals[meta->visual_index];
            if (visual->ops == NULL || visual->ops->stage_attach == NULL)
                continue;
            uint64_t attach_serial = meta->source_attach_serial;
            bool found = false;
            for (uint32_t pi = 0; !found && pi < figure->panel_count; pi++)
            {
                const DvzPanel* panel = &figure->panels[pi];
                for (uint32_t ai = 0; ai < panel->visual_count; ai++)
                {
                    const DvzPanelAttach* attach = &panel->visuals[ai];
                    if (attach->attach_serial != attach_serial)
                        continue;
                    if (attach->visual != visual)
                        return false;
                    DvzVisualAttachDrawFacts facts = {0};
                    facts.max_buffer_size = figure->emit_max_buffer_size;
                    // The physical target and actual attachment are what a later query cannot
                    // recompute from scene state; the family keeps them with its status.
                    _scene_raster_emit_extent(cfg, &facts.target_width, &facts.target_height);
                    if (!_scene_frame_plan_draw_columns(
                            plan, &plan->nodes[ni], vi, cfg, &facts.columns) ||
                        !_scene_frame_plan_draw_target(
                            plan, &plan->nodes[ni], cfg, &facts.raster) ||
                        !visual->ops->stage_attach(figure, panel, attach, &facts))
                        return false;
                    found = true;
                    break;
                }
            }
            if (!found)
                return false;
        }
    }

    // Every draw is staged: plan each attachment's representation once.
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        const DvzPanel* panel = &figure->panels[pi];
        for (uint32_t ai = 0; ai < panel->visual_count; ai++)
        {
            const DvzPanelAttach* attach = &panel->visuals[ai];
            const DvzVisual* visual = attach->visual;
            if (visual == NULL || visual->ops == NULL || visual->ops->plan_attach == NULL)
                continue;
            bool drawn = false;
            for (uint32_t ni = 0; !drawn && ni < plan->count; ni++)
            {
                const DvzFramePlanNode* node = &plan->nodes[ni];
                if (node->type != DVZ_FRAME_PLAN_NODE_RENDER)
                    continue;
                for (uint32_t vi = 0; !drawn && vi < node->u.render.visual_count; vi++)
                    drawn = node->u.render.visual_metadata[vi].source_attach_serial ==
                            attach->attach_serial;
            }
            if (drawn && !visual->ops->plan_attach(figure, plan, panel, attach, cfg))
                return false;
        }
    }

    // Every attachment is planned: build the stroke bundles that fallbacks need, release the
    // unused ones, and retire the envelope resources that no longer back a draw.
    return _scene_path_envelope_finish_plan(figure, plan);
}



/**
 * Clear dirty scene state after one successful figure emit.
 *
 * @param figure the emitted figure
 */
static void _scene_commit_emit_success(DvzFigure* figure)
{
    ANN(figure);
    ANN(figure->scene);
    figure->emit_serial++;
    figure->envelope_sweep_pending = figure->envelope_sweep_staged;
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        DvzPanel* panel = &figure->panels[pi];
        if (panel->lights.gpu_upload_pending)
        {
            panel->lights.gpu_dirty = false;
            panel->lights.gpu_realized = true;
            panel->lights.gpu_upload_pending = false;
        }
        for (uint32_t vi = 0; vi < panel->visual_count; vi++)
        {
            DvzVisual* visual = panel->visuals[vi].visual;
            if (visual == NULL || !visual->visible)
                continue;
            // Commit before the dirty ranges below are cleared: the hook reads the emitted state.
            _scene_commit_visual_family_derived_uploads(visual);
            if (visual->ops != NULL && visual->ops->commit_attach != NULL)
                visual->ops->commit_attach(figure, panel, &panel->visuals[vi]);
            uint32_t visual_index = (uint32_t)(visual - figure->scene->visuals);
            const char* typed_names[2] = {"state_index", "fragment_clip"};
            for (uint32_t slot = 0; slot < 2; slot++)
            {
                int ai = _attr_index(visual, typed_names[slot]);
                if (ai >= 0 && visual->attrs[ai].data != NULL)
                    figure->typed_attr_consumed[visual_index][slot] = visual->attrs[ai].version;
            }
            figure->typed_attr_visual_ids[visual_index] = visual->id;
            DvzItemStateBuffer* bank = _visual_family_state(visual)->item_state_bank;
            if (bank != NULL)
            {
                DvzSceneBuffer* buffers[2] = {bank->words, bank->style};
                for (uint32_t bi = 0; bi < 2; bi++)
                {
                    uint32_t idx = (uint32_t)(buffers[bi] - figure->scene->buffers);
                    figure->item_state_consumed[idx] = buffers[bi]->content_revision;
                    figure->item_state_consumed_ids[idx] = buffers[bi]->id;
                }
            }
            for (uint32_t ai = 0; ai < visual->attr_count; ai++)
            {
                visual->attrs[ai].dirty_item_count = 0;
                if (visual->attrs[ai].buffer != NULL)
                    visual->attrs[ai].buffer->dirty = false;
            }
            if (_visual_family_state(visual)->buffer != NULL)
                _visual_family_state(visual)->buffer->dirty = false;
            if (
                visual->type == DVZ_VISUAL_TYPE_POINT || visual->type == DVZ_VISUAL_TYPE_PIXEL ||
                visual->type == DVZ_VISUAL_TYPE_MARKER ||
                visual->type == DVZ_VISUAL_TYPE_SEGMENT ||
                visual->type == DVZ_VISUAL_TYPE_PATH ||
                visual->type == DVZ_VISUAL_TYPE_PRIMITIVE ||
                visual->type == DVZ_VISUAL_TYPE_MESH ||
                visual->type == DVZ_VISUAL_TYPE_SPHERE)
            {
                int normal_idx = _attr_index(visual, "normal");
                bool has_normals =
                    normal_idx >= 0 && visual->attrs[normal_idx].data != NULL &&
                    visual->attrs[normal_idx].item_count > 0;
                bool point_like = visual->type == DVZ_VISUAL_TYPE_POINT ||
                                  visual->type == DVZ_VISUAL_TYPE_PIXEL ||
                                  visual->type == DVZ_VISUAL_TYPE_MARKER ||
                                  visual->type == DVZ_VISUAL_TYPE_SPHERE ||
                                  visual->type == DVZ_VISUAL_TYPE_MESH;
                bool stroke_family = visual->type == DVZ_VISUAL_TYPE_SEGMENT ||
                                     visual->type == DVZ_VISUAL_TYPE_PATH;
                if (!stroke_family && (point_like || has_normals))
                    _visual_family_state(visual)->material_params_dirty = false;
                if (point_like)
                    _visual_family_state(visual)->item_state_style_params_dirty = false;
            }
            // Segments, stroked paths and vectors upload their material params only with a usable
            // source, so they stay dirty after an emission that skipped the visual before
            // appending them. A representation without material params (thin path) settles here.
            if (
                (visual->type == DVZ_VISUAL_TYPE_SEGMENT || visual->type == DVZ_VISUAL_TYPE_PATH ||
                 visual->type == DVZ_VISUAL_TYPE_VECTOR) &&
                (!_scene_visual_needs_material_params(visual) ||
                 _visual_family_state(visual)->material_params_staged_attempt ==
                     figure->scene->emit_attempt_serial))
            {
                _visual_family_state(visual)->material_params_dirty = false;
            }
            if (
                visual->type == DVZ_VISUAL_TYPE_IMAGE ||
                visual->type == DVZ_VISUAL_TYPE_GLYPH ||
                visual->type == DVZ_VISUAL_TYPE_LABELS ||
                visual->type == DVZ_VISUAL_TYPE_VOLUME ||
                visual->type == DVZ_VISUAL_TYPE_MESH)
            {
                _scene_visual_texture_mark_clean(visual);
            }
            if (visual->type == DVZ_VISUAL_TYPE_VOLUME)
                _visual_family_state(visual)->volume_realized_version = _visual_family_state(visual)->volume.version;
            if (visual->type == DVZ_VISUAL_TYPE_LABELS)
                _visual_family_state(visual)->labels_realized_version = _visual_family_state(visual)->labels.version;
            if (
                visual->type == DVZ_VISUAL_TYPE_IMAGE || visual->type == DVZ_VISUAL_TYPE_MESH ||
                visual->type == DVZ_VISUAL_TYPE_LABELS)
            {
                _visual_family_state(visual)->field_sampling_realized_version =
                    _visual_family_state(visual)->field_sampling_version;
            }
        }
    }
    for (uint32_t ci = 0; ci < figure->compute_count; ci++)
    {
        DvzSceneCompute* compute = figure->computes[ci];
        if (compute == NULL)
            continue;
        for (uint32_t bi = 0; bi < compute->binding_count; bi++)
        {
            if (compute->bindings[bi].active && compute->bindings[bi].buffer != NULL)
                compute->bindings[bi].buffer->dirty = false;
        }
    }
    for (uint32_t i = 0; i < figure->scene->field_count; i++)
        _scene_refresh_field_dirty_state(figure->scene, &figure->scene->fields[i]);
}



/**
 * Return whether a figure has retained scene work waiting for another emitted frame.
 *
 * @param figure the figure to inspect
 * @return whether dirty retained state is pending for this figure
 */
bool _scene_figure_has_pending_render_work(const DvzFigure* figure)
{
    if (figure == NULL)
        return false;
    // Envelope buffers that the last sweep could not retire yet.
    if (figure->envelope_sweep_pending)
        return true;

    for (uint32_t i = 0; i < figure->panel_count; i++)
    {
        const DvzPanel* panel = &figure->panels[i];
        if (
            (panel->lights.gpu_dirty && _scene_panel_needs_lights(panel)) ||
            _scene_panel_has_pending_visual_work(panel) ||
            _scene_panel_has_pending_adornment_work(panel))
        {
            return true;
        }
    }
    return false;
}



bool _scene_visual_mutation_allowed(const DvzScene* scene, const char* action)
{
    (void)scene;
    (void)action;
    return true;
}


/**
 * Emit one figure inside an established physical-target attempt context.
 *
 * @param figure the figure
 * @param caps optional capability snapshot
 * @param report optional diagnostic report
 * @param cfg effective emission configuration with a resolved physical target
 * @return an owned DRP2 stream, or NULL on failure
 */
static DvzDrp2CommandStream* _scene_figure_emit_stream_attempt(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report,
    const DvzFramePlanEmitConfig* cfg)
{
    ANN(figure);
    ANN(figure->scene);
    ANN(figure->scene->emitter);
    DvzFramePlanEmitter* emitter = figure->scene->emitter;

    DvzCapabilitySnapshot default_caps;
    DvzDiagnosticReport local_report;
    DvzFramePlanEmitConfig default_cfg;
    _scene_emit_defaults(&caps, &default_caps, &report, &local_report, &cfg, &default_cfg);
    if (!dvz_capability_snapshot_valid(caps))
        return NULL;
    // Representation planning is bounded by this attempt's snapshot, never the scene default.
    figure->emit_max_buffer_size = caps->max_buffer_size;
    figure->envelope_sweep_staged = false;
    DvzSceneEmitTiming* timing = &figure->last_emit_timing;
    dvz_memset(timing, sizeof(*timing), 0, sizeof(*timing));
    uint64_t phase_start = figure->emit_timing_enabled ? dvz_time_monotonic_ns() : 0;
    float next_device_scale_x = _scene_scale_or_one(cfg->device_scale_x);
    float next_device_scale_y = _scene_scale_or_one(cfg->device_scale_y);
    float next_render_scale = _scene_scale_or_one(cfg->render_scale);
    float next_user_scale = _scene_scale_or_one(cfg->user_scale);
    bool screen_scale_changed =
        fabsf(figure->device_scale_x - next_device_scale_x) > 1e-6f ||
        fabsf(figure->device_scale_y - next_device_scale_y) > 1e-6f ||
        fabsf(figure->render_scale - next_render_scale) > 1e-6f ||
        fabsf(figure->user_scale - next_user_scale) > 1e-6f;
    figure->device_scale_x = next_device_scale_x;
    figure->device_scale_y = next_device_scale_y;
    figure->render_scale = next_render_scale;
    figure->user_scale = next_user_scale;
    if (screen_scale_changed)
        _scene_figure_mark_screen_space_dirty(figure);

    if (!_scene_figure_resolve_layouts(figure))
    {
        (void)dvz_diagnostic_report_add(report, "scene grid layout resolution failed");
        return NULL;
    }

    char figure_id[64];
    _scene_figure_id(figure, figure_id, sizeof(figure_id));

    if (!_scene_figure_validate_transparency_modes(figure, figure_id, report))
        return NULL;

    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
        (void)_scene_panel_sync_fly_pivot_marker(&figure->panels[pi]);
    // Guide lines and spans are prepared with the uploads, after the aligned grid solve.
    _scene_prepare_bars_visuals(figure);
    _scene_prepare_band_visuals(figure);
    if (figure->emit_timing_enabled)
    {
        timing->prepare_ns = dvz_time_monotonic_ns() - phase_start;
        phase_start = dvz_time_monotonic_ns();
    }

    DvzFramePlan* plan = dvz_frame_plan(figure_id, 0);
    if (plan == NULL)
        return NULL;
    // Transparent output keeps associated working color; product and draw contracts follow it.
    plan->associated_scene_color = (cfg->flags & DVZ_FRAME_PLAN_EMIT_TRANSPARENT) != 0;
    // Legacy shaders blend sRGB-encoded RGB; the working color keeps that encoding until the
    // final output pass decodes it.
    plan->associated_scene_color_encoding =
        cfg->color_pipeline == DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND
            ? DVZ_RENDER_PRODUCT_ENCODING_SRGB_SCENE_COLOR
            : DVZ_RENDER_PRODUCT_ENCODING_LINEAR_SCENE_COLOR;

    if (!_scene_append_buffer_retirements(figure->scene, plan))
    {
        (void)dvz_diagnostic_report_add(report, "scene buffer retirement planning failed");
        dvz_frame_plan_destroy(plan);
        return NULL;
    }

    // A new attempt: derived uploads and draw facts staged from here commit only if this
    // attempt succeeds.
    figure->scene->emit_attempt_serial++;
    if (!_scene_emit_visual_uploads(figure, plan, report))
    {
        (void)dvz_diagnostic_report_add(report, "scene visual upload preparation failed");
        dvz_frame_plan_destroy(plan);
        return NULL;
    }
    _scene_emit_panel_light_uploads(figure, plan, figure_id, report);
    if (!_scene_emit_compute_passes(figure, plan, report))
    {
        (void)dvz_diagnostic_report_add(report, "scene compute FramePlan emission failed");
        dvz_frame_plan_destroy(plan);
        return NULL;
    }

    _scene_panel_diagnostics_begin(figure);
    bool panels_ok = true;
    uint32_t graph_report_start = dvz_diagnostic_report_count(report);
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        uint32_t first_node = plan->count;
        uint64_t panel_start = 0;
        if (figure->panel_diagnostics_enabled)
            panel_start = dvz_time_monotonic_ns();
        bool panel_ok =
            _scene_emit_panel_render_caps(figure, pi, plan, figure_id, caps, report);
        if (figure->panel_diagnostics_enabled)
            _scene_panel_diagnostics_record(
                figure, pi, plan, first_node, dvz_time_monotonic_ns() - panel_start, panel_ok);
        panels_ok = panel_ok && panels_ok;
    }
    if (!panels_ok || !_scene_stage_attach_draw_facts(figure, plan, cfg))
    {
        if (dvz_diagnostic_report_count(report) == graph_report_start)
            (void)dvz_diagnostic_report_add(report, "scene FramePlan graph emission failed");
        _scene_panel_diagnostics_finish(figure, false);
        dvz_frame_plan_destroy(plan);
        return NULL;
    }
    if (figure->emit_timing_enabled)
    {
        timing->plan_ns = dvz_time_monotonic_ns() - phase_start;
        phase_start = dvz_time_monotonic_ns();
    }

    DvzDiagnosticReport contract_report;
    dvz_diagnostic_report_init(&contract_report);
    bool contracts_ok =
        _scene_frame_plan_contracts_validate_ex(figure, plan, caps, &contract_report);
    if (!contracts_ok)
    {
        for (uint32_t i = 0; i < dvz_diagnostic_report_count(&contract_report); i++)
        {
            const char* message = dvz_diagnostic_report_get(&contract_report, i);
            if (message != NULL)
            {
                log_error("scene render contract validation failed: %s", message);
                (void)dvz_diagnostic_report_add_with_severity(
                    report, dvz_diagnostic_report_get_severity(&contract_report, i), message);
            }
        }
        _scene_panel_diagnostics_finish(figure, false);
        dvz_frame_plan_destroy(plan);
        return NULL;
    }

    _scene_report_capability_fallbacks(plan, caps, report);
    if (figure->emit_timing_enabled)
    {
        timing->contract_ns = dvz_time_monotonic_ns() - phase_start;
        phase_start = dvz_time_monotonic_ns();
    }

    _scene_frame_plan_trace(figure, plan);

    DvzDrp2CommandStream* stream =
        dvz_frame_plan_emitter_emit_drp2(emitter, plan, caps, report, cfg);
    if (stream != NULL && !_scene_freeze_stream_payloads(stream))
    {
        (void)dvz_diagnostic_report_add(report, "scene DRP2 stream payload freeze failed");
        dvz_drp2_stream_destroy(stream);
        stream = NULL;
    }
    if (stream != NULL)
    {
        figure->scene->buffer_retirement_count = 0;
        figure->committed_render_caps = *caps;
        figure->committed_render_cfg = *cfg;
        figure->committed_render_exec = figure->emit_exec;
        figure->has_committed_render_context = true;
        _scene_commit_emit_success(figure);
    }
    _scene_panel_diagnostics_finish(figure, stream != NULL);
    if (figure->emit_timing_enabled)
    {
        timing->emit_ns = dvz_time_monotonic_ns() - phase_start;
        phase_start = dvz_time_monotonic_ns();
    }

    dvz_frame_plan_destroy(plan);
    if (figure->emit_timing_enabled)
        timing->cleanup_ns = dvz_time_monotonic_ns() - phase_start;
    return stream;
}



DvzDrp2CommandStream* _scene_figure_emit_stream_ex(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report,
    const DvzFramePlanEmitConfig* cfg)
{
    ANN(figure);

    // The execution scope handed over by the owner that will execute this emission, consumed by
    // this entry only: a nested or later emission without an owner hand-over plans as UNKNOWN.
    const DvzSceneExecKey exec = figure->emit_exec_next;
    dvz_memset(
        &figure->emit_exec_next, sizeof(figure->emit_exec_next), 0, sizeof(DvzSceneExecKey));

    // One effective configuration: planning, raster commands and column status share its target.
    DvzFramePlanEmitConfig effective = cfg != NULL ? *cfg : dvz_frame_plan_emit_config();
    _scene_raster_emit_extent(&effective, &effective.target_width, &effective.target_height);
    if (effective.target_width > DVZ_SCENE_RASTER_MAX_EXTENT ||
        effective.target_height > DVZ_SCENE_RASTER_MAX_EXTENT)
    {
        if (report != NULL)
            (void)dvz_diagnostic_report_add(report, "scene emission target extent is unsupported");
        return NULL;
    }

    // The attempt context is scoped to this call and restored on every return, including
    // failures and nested emission, so private planning never sees a stale target.
    // The capability snapshot of this attempt bounds representation planning too; the
    // scene-level default snapshot does not.
    const bool previous_active = figure->emit_target_active;
    const uint32_t previous_width = figure->emit_target_width;
    const uint32_t previous_height = figure->emit_target_height;
    const uint64_t previous_max_buffer = figure->emit_max_buffer_size;
    const DvzSceneExecKey previous_exec = figure->emit_exec;
    figure->emit_target_active = true;
    figure->emit_target_width = effective.target_width;
    figure->emit_target_height = effective.target_height;
    figure->emit_max_buffer_size = 0; /* set by the attempt from its resolved snapshot */
    figure->emit_exec = exec;
    DvzDrp2CommandStream* stream =
        _scene_figure_emit_stream_attempt(figure, caps, report, &effective);
    figure->emit_target_active = previous_active;
    figure->emit_target_width = previous_width;
    figure->emit_target_height = previous_height;
    figure->emit_max_buffer_size = previous_max_buffer;
    figure->emit_exec = previous_exec;

    // A target-only change moves every raster domain without touching authored screen-space
    // sizes: advance query freshness, but do not mark screen-space attributes dirty.
    if (stream != NULL && (figure->committed_target_width != effective.target_width ||
                           figure->committed_target_height != effective.target_height))
    {
        if (figure->committed_target_width != 0)
            figure->query_input_revision = figure->query_input_revision == UINT64_MAX
                                               ? 1
                                               : figure->query_input_revision + 1;
        figure->committed_target_width = effective.target_width;
        figure->committed_target_height = effective.target_height;
    }
    return stream;
}



/**
 * Enable or disable detailed timing for one figure's emission path.
 *
 * @param figure figure to configure
 * @param enabled whether timing is enabled
 */
void _scene_figure_emit_timing_enable(DvzFigure* figure, bool enabled)
{
    if (figure == NULL)
        return;
    figure->emit_timing_enabled = enabled;
    dvz_memset(
        &figure->last_emit_timing, sizeof(figure->last_emit_timing), 0,
        sizeof(figure->last_emit_timing));
}



/**
 * Return detailed timing for the most recent figure emission.
 *
 * @param figure figure whose timing should be read
 * @param timing destination timing structure
 * @return true when timing is enabled and available
 */
bool _scene_figure_emit_timing_get(const DvzFigure* figure, DvzSceneEmitTiming* timing)
{
    if (figure == NULL || timing == NULL || !figure->emit_timing_enabled)
        return false;
    *timing = figure->last_emit_timing;
    return true;
}



/**
 * Emit one frame artifact that the caller will execute in a known execution scope.
 *
 * Only an owner that actually executes the artifact in that scope may call this, with facts it
 * verified (executor, submission regime, device and driver identity). The scope selects the
 * AUTO calibration row and the density warning boundary of this one emission; it is not stored
 * in the artifact and is restored on return. An unknown or inconsistent scope plans as UNKNOWN.
 *
 * @param figure the figure
 * @param caps optional capability snapshot
 * @param report optional diagnostic report
 * @param cfg optional emission configuration
 * @param exec verified execution scope, or NULL for UNKNOWN
 * @return the artifact, as dvz_figure_emit_frame()
 */
DvzSceneFrameArtifact* _scene_figure_emit_frame_exec(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report,
    const DvzFramePlanEmitConfig* cfg, const DvzSceneExecKey* exec)
{
    ANN(figure);
    const DvzSceneExecKey previous_next = figure->emit_exec_next;
    if (_path_exec_key_known(exec))
        figure->emit_exec_next = *exec;
    else
        dvz_memset(
            &figure->emit_exec_next, sizeof(figure->emit_exec_next), 0, sizeof(DvzSceneExecKey));
    DvzSceneFrameArtifact* artifact = dvz_figure_emit_frame(figure, caps, report, cfg);
    figure->emit_exec_next = previous_next;
    return artifact;
}



DvzSceneFrameArtifact* dvz_figure_emit_frame(
    DvzFigure* figure, const DvzCapabilitySnapshot* caps, DvzDiagnosticReport* report,
    const DvzFramePlanEmitConfig* cfg)
{
    ANN(figure);
    const uint64_t resource_version = figure->artifact_resource_version + 1;
    const uint64_t frame_index = figure->artifact_frame_index + 1;
    DvzSceneFrameArtifact* artifact =
        _scene_emit_frame_artifact(figure, caps, report, cfg, resource_version, frame_index);
    if (artifact != NULL)
    {
        figure->artifact_resource_version = resource_version;
        figure->artifact_frame_index = frame_index;
    }
    return artifact;
}



void dvz_scene_frame_artifact_destroy(DvzSceneFrameArtifact* artifact)
{
    _scene_frame_artifact_destroy(artifact);
}



DvzSceneFrameArtifactStatus dvz_scene_frame_artifact_status(
    const DvzSceneFrameArtifact* artifact)
{
    return _scene_frame_artifact_status(artifact);
}



const DvzDrp2CommandStream*
dvz_scene_frame_artifact_stream(const DvzSceneFrameArtifact* artifact)
{
    return _scene_frame_artifact_stream(artifact);
}



char* dvz_scene_frame_artifact_json(const DvzSceneFrameArtifact* artifact, const char* name)
{
    const DvzDrp2CommandStream* stream = dvz_scene_frame_artifact_stream(artifact);
    return stream != NULL ? dvz_drp2_stream_json(stream, name) : NULL;
}



uint64_t dvz_scene_frame_artifact_resource_version(const DvzSceneFrameArtifact* artifact)
{
    return _scene_frame_artifact_resource_version(artifact);
}



uint64_t dvz_scene_frame_artifact_frame_index(const DvzSceneFrameArtifact* artifact)
{
    return _scene_frame_artifact_frame_index(artifact);
}



bool dvz_scene_frame_artifact_get_packet(
    const DvzSceneFrameArtifact* artifact, DvzDrp2PacketKind kind, const void** packet,
    uint64_t* packet_size, const void** arena, uint64_t* arena_size)
{
    return _scene_frame_artifact_get_packet(artifact, kind, packet, packet_size, arena, arena_size);
}
