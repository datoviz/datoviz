/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Transparent output emission tests                                                            */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "common.h"
#include "shaders/_shader_registry.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define TRANSPARENT_TEST_TARGET_ID 4242u
#define TRANSPARENT_TEST_SIZE      64u

typedef struct
{
    uint32_t pass_count;
    uint32_t clear_count;
    uint32_t nonzero_alpha_clear_count;
    uint64_t first_pass_texture_id;
    bool first_pass_clears;
    uint32_t last_working_pass_index;
    uint32_t last_final_pass_index;
    uint64_t working_texture_id;
    uint32_t working_pipeline_count;
    uint32_t working_blended_source_over_count;
    uint32_t working_unblended_count;
} TransparentStreamFacts;



/**
 * Return the capabilities shared by the transparent-output stream tests.
 *
 * @param float_targets whether rgba16float render targets are available
 * @return capability snapshot
 */
static DvzCapabilitySnapshot _transparent_caps(bool float_targets)
{
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.shader_format_glsl = true;
    caps.shader_format_wgsl = true;
    caps.supports_color_blending = true;
    caps.max_vertex_buffers = 8;
    caps.max_bind_groups = 4;
    caps.max_color_sample_count = 4;
    caps.max_depth_sample_count = 4;
    caps.render_target_format_rgba16float = float_targets;
    return caps;
}



/**
 * Add one OPAQUE point with half authored alpha at the panel center.
 *
 * @param scene scene owning the visual
 * @param panel destination panel
 * @return whether the point was added
 */
static bool _transparent_add_opaque_point(DvzScene* scene, DvzPanel* panel)
{
    ANN(scene);
    ANN(panel);
    DvzVisual* visual = dvz_point(scene, 0);
    vec3 position[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor color = {255, 0, 0, 128};
    float size = 12.0f;
    return visual != NULL && dvz_visual_set_data(visual, "position", position, 1) == 0 &&
           dvz_visual_set_data(visual, "color", &color, 1) == 0 &&
           dvz_visual_set_data(visual, "size", &size, 1) == 0 &&
           dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_OPAQUE) == DVZ_OK &&
           dvz_panel_add_visual(panel, visual, NULL) == 0;
}



/**
 * Build a one-panel figure with a partial-alpha background and one OPAQUE point.
 *
 * @param scene destination scene
 * @param msaa optional panel MSAA descriptor
 * @return figure, or NULL on failure
 */
static DvzFigure* _transparent_figure(DvzScene* scene, const DvzMsaaDesc* msaa)
{
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, TRANSPARENT_TEST_SIZE, TRANSPARENT_TEST_SIZE, 0);
    if (figure == NULL)
        return NULL;
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.25f, 0.25f, 0.5f, 0.5f});
    if (panel == NULL ||
        dvz_panel_set_background_color(panel, dvz_color_rgba(0, 0, 255, 128)) != 0)
        return NULL;
    if (msaa != NULL && dvz_panel_set_msaa(panel, msaa) != DVZ_OK)
        return NULL;
    if (!_transparent_add_opaque_point(scene, panel))
        return NULL;
    return figure;
}



/**
 * Build the default transparent-output test figure.
 *
 * @param scene destination scene
 * @return figure, or NULL on failure
 */
static DvzFigure* _transparent_background_figure(DvzScene* scene)
{
    return _transparent_figure(scene, NULL);
}



/**
 * Return whether a diagnostic report contains a substring.
 *
 * @param report diagnostic report
 * @param needle substring to look for
 * @return whether any message contains the substring
 */
static bool _transparent_report_contains(const DvzDiagnosticReport* report, const char* needle)
{
    ANN(report);
    ANN(needle);
    for (uint32_t i = 0; i < dvz_diagnostic_report_count(report); i++)
    {
        const char* message = dvz_diagnostic_report_get(report, i);
        if (message != NULL && strstr(message, needle) != NULL)
            return true;
    }
    return false;
}



/**
 * Count fragment shader modules whose source contains a substring.
 *
 * @param stream emitted command stream
 * @param needle substring to look for
 * @return number of matching fragment modules
 */
static uint32_t
_transparent_fragment_source_count(const DvzDrp2CommandStream* stream, const char* needle)
{
    ANN(stream);
    ANN(needle);
    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE ||
            strcmp(cmd->u.create_shader_module.stage, "FRAGMENT") != 0 ||
            cmd->u.create_shader_module.code == NULL)
            continue;
        if (strstr(cmd->u.create_shader_module.code, needle) != NULL)
            count++;
    }
    return count;
}



/**
 * Return the emission config shared by the transparent-output stream tests.
 *
 * @param transparent whether to request transparent output
 * @return emission config
 */
static DvzFramePlanEmitConfig _transparent_emit_config(bool transparent)
{
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.external_color_target = true;
    cfg.color_target_id = TRANSPARENT_TEST_TARGET_ID;
    cfg.color_target_format = DVZ_FORMAT_R8G8B8A8_UNORM;
    cfg.target_width = TRANSPARENT_TEST_SIZE;
    cfg.target_height = TRANSPARENT_TEST_SIZE;
    // An opaque caller clear must not leak into transparent output.
    cfg.clear_color[0] = 0.2f;
    cfg.clear_color[1] = 0.3f;
    cfg.clear_color[2] = 0.4f;
    cfg.clear_color[3] = 1.0f;
    if (transparent)
        cfg.flags |= DVZ_FRAME_PLAN_EMIT_TRANSPARENT;
    return cfg;
}



/**
 * Return whether a color target uses associated source-over with straight shader output.
 *
 * @param target pipeline color target
 * @return whether the exact source-over factors are present
 */
static bool _transparent_target_is_source_over(const DvzDrp2ColorTarget* target)
{
    ANN(target);
    return target->blend_enabled && target->src_color_blend_factor == DVZ_BLEND_FACTOR_SRC_ALPHA &&
           target->dst_color_blend_factor == DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA &&
           target->src_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE &&
           target->dst_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
}



/**
 * Return whether a color target blends associated shader output source-over.
 *
 * @param target pipeline color target
 * @return whether the source color factor is ONE and the destination factors are 1 - src alpha
 */
static bool _transparent_target_is_associated_source(const DvzDrp2ColorTarget* target)
{
    ANN(target);
    return target->blend_enabled && target->src_color_blend_factor == DVZ_BLEND_FACTOR_ONE &&
           target->dst_color_blend_factor == DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA &&
           target->src_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE &&
           target->dst_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
}



/**
 * Return whether a color target adds associated shader output with source-over alpha coverage.
 *
 * @param target pipeline color target
 * @return whether color uses ONE / ONE and alpha uses ONE / ONE_MINUS_SRC_ALPHA
 */
static bool _transparent_target_is_associated_additive(const DvzDrp2ColorTarget* target)
{
    ANN(target);
    return target->blend_enabled && target->src_color_blend_factor == DVZ_BLEND_FACTOR_ONE &&
           target->dst_color_blend_factor == DVZ_BLEND_FACTOR_ONE &&
           target->src_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE &&
           target->dst_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
}



/**
 * Return whether a color target uses the straight-color ADDITIVE factors.
 *
 * @param target pipeline color target
 * @return whether color uses SRC_ALPHA / ONE and alpha uses ONE / ONE_MINUS_SRC_ALPHA
 */
static bool _transparent_target_is_straight_additive(const DvzDrp2ColorTarget* target)
{
    ANN(target);
    return target->blend_enabled && target->src_color_blend_factor == DVZ_BLEND_FACTOR_SRC_ALPHA &&
           target->dst_color_blend_factor == DVZ_BLEND_FACTOR_ONE &&
           target->src_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE &&
           target->dst_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
}



/**
 * Count render pipelines whose first color target blends associated shader output.
 *
 * @param stream emitted command stream
 * @return number of matching pipelines, whatever their target format
 */
static uint32_t _transparent_associated_source_count(const DvzDrp2CommandStream* stream)
{
    ANN(stream);
    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd != NULL && cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE &&
            cmd->u.create_render_pipeline.color_target_count > 0 &&
            _transparent_target_is_associated_source(
                &cmd->u.create_render_pipeline.color_targets[0]))
            count++;
    }
    return count;
}



/**
 * Return the first color target of the first render pipeline whose label contains a part.
 *
 * @param stream emitted command stream
 * @param label_part label substring to look for
 * @return color target, or NULL when no pipeline matches
 */
static const DvzDrp2ColorTarget*
_transparent_pipeline_target(const DvzDrp2CommandStream* stream, const char* label_part)
{
    ANN(stream);
    ANN(label_part);
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE ||
            cmd->u.create_render_pipeline.color_target_count == 0)
            continue;
        const char* label = dvz_drp2_stream_label(stream, cmd->u.create_render_pipeline.id);
        if (label != NULL && strstr(label, label_part) != NULL)
            return &cmd->u.create_render_pipeline.color_targets[0];
    }
    return NULL;
}



/**
 * Return the first color target of the composite volume pipeline in a stream.
 *
 * @param stream emitted command stream
 * @return color target, or NULL when the stream has no composite volume pipeline
 */
static const DvzDrp2ColorTarget*
_transparent_volume_pipeline_target(const DvzDrp2CommandStream* stream)
{
    return _transparent_pipeline_target(stream, "vol_composite");
}



/**
 * Build a one-panel figure with one composite volume over a uniform red RGBA8 field.
 *
 * @param scene destination scene
 * @param alpha_mode volume alpha mode
 * @param blend_mode volume blend mode
 * @param out_panel optional output panel
 * @param out_volume optional output volume visual
 * @return figure, or NULL on failure
 */
static DvzFigure* _transparent_volume_figure_ex(
    DvzScene* scene, DvzAlphaMode alpha_mode, DvzBlendMode blend_mode, DvzPanel** out_panel,
    DvzVisual** out_volume)
{
    ANN(scene);
    DvzFigure* figure = dvz_figure(scene, TRANSPARENT_TEST_SIZE, TRANSPARENT_TEST_SIZE, 0);
    if (figure == NULL)
        return NULL;
    DvzPanel* panel = dvz_panel(figure, &(DvzPanelDesc){0.0f, 0.0f, 1.0f, 1.0f});
    DvzVisual* volume = dvz_volume(scene, 0);
    DvzSampledField* field = dvz_sampled_field(
        scene, &(DvzSampledFieldDesc){
                   DVZ_STRUCT_INIT_FIELDS(DvzSampledFieldDesc),
                   .dim = DVZ_FIELD_DIM_3D,
                   .format = DVZ_FIELD_FORMAT_RGBA8_UNORM,
                   .semantic = DVZ_FIELD_SEMANTIC_COLOR,
                   .width = 2,
                   .height = 2,
                   .depth = 2,
               });
    if (panel == NULL || volume == NULL || field == NULL)
        return NULL;
    DvzColor voxels[8] = {0};
    for (uint32_t i = 0; i < 8; i++)
        voxels[i] = (DvzColor){255, 0, 0, 64};
    DvzFieldDataView view = {
        DVZ_STRUCT_INIT_FIELDS(DvzFieldDataView),
        .data = voxels,
        .bytes_per_row = 2 * sizeof(DvzColor),
        .rows_per_image = 2,
    };
    if (dvz_sampled_field_set_data(field, &view) != DVZ_OK ||
        dvz_visual_set_field(volume, "field", field) != DVZ_OK ||
        dvz_volume_set_render_mode(volume, DVZ_VOLUME_RENDER_COMPOSITE) != 0 ||
        dvz_visual_set_alpha_mode(volume, alpha_mode) != 0 ||
        (blend_mode != DVZ_BLEND_SOURCE_OVER &&
         dvz_visual_set_blend_mode(volume, blend_mode) != DVZ_OK) ||
        dvz_panel_add_visual(panel, volume, NULL) != 0)
        return NULL;
    if (out_panel != NULL)
        *out_panel = panel;
    if (out_volume != NULL)
        *out_volume = volume;
    return figure;
}



/**
 * Build a one-panel figure with one composite volume over a uniform red RGBA8 field.
 *
 * @param scene destination scene
 * @param alpha_mode volume alpha mode
 * @param blend_mode volume blend mode
 * @return figure, or NULL on failure
 */
static DvzFigure*
_transparent_volume_figure(DvzScene* scene, DvzAlphaMode alpha_mode, DvzBlendMode blend_mode)
{
    return _transparent_volume_figure_ex(scene, alpha_mode, blend_mode, NULL, NULL);
}



/**
 * Collect the stream facts the transparent-output contract constrains.
 *
 * @param stream emitted command stream
 * @param working_format format of the working target to look for
 * @param out output facts
 */
static void _transparent_stream_facts(
    const DvzDrp2CommandStream* stream, uint32_t working_format, TransparentStreamFacts* out)
{
    ANN(stream);
    ANN(out);
    dvz_memset(out, sizeof(*out), 0, sizeof(*out));
    out->last_working_pass_index = UINT32_MAX;
    out->last_final_pass_index = UINT32_MAX;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL)
            continue;
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_TEXTURE && out->working_texture_id == 0 &&
            cmd->u.create_texture.format == working_format &&
            cmd->u.create_texture.id != TRANSPARENT_TEST_TARGET_ID &&
            (cmd->u.create_texture.usage & DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT) != 0 &&
            (cmd->u.create_texture.usage & DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING) != 0)
        {
            out->working_texture_id = cmd->u.create_texture.id;
        }
        else if (
            cmd->type == DVZ_DRP2_COMMAND_BEGIN_RENDER_PASS &&
            cmd->u.begin_render_pass.color_attachment_count > 0)
        {
            const DvzDrp2ColorAttachment* attachment =
                &cmd->u.begin_render_pass.color_attachments[0];
            if (out->pass_count == 0)
            {
                out->first_pass_texture_id = attachment->texture_id;
                out->first_pass_clears = attachment->load_op == DVZ_DRP2_ATTACHMENT_LOAD_CLEAR;
            }
            out->pass_count++;
            if (attachment->load_op == DVZ_DRP2_ATTACHMENT_LOAD_CLEAR)
            {
                out->clear_count++;
                if (attachment->clear_color[3] != 0.0f)
                    out->nonzero_alpha_clear_count++;
            }
            if (attachment->texture_id == out->working_texture_id)
                out->last_working_pass_index = i;
            if (attachment->texture_id == TRANSPARENT_TEST_TARGET_ID)
                out->last_final_pass_index = i;
        }
        else if (
            cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE &&
            cmd->u.create_render_pipeline.color_target_count > 0 &&
            cmd->u.create_render_pipeline.color_targets[0].format == working_format)
        {
            const DvzDrp2ColorTarget* target = &cmd->u.create_render_pipeline.color_targets[0];
            out->working_pipeline_count++;
            if (_transparent_target_is_source_over(target))
                out->working_blended_source_over_count++;
            if (!target->blend_enabled)
                out->working_unblended_count++;
        }
    }
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Transparent emission clears to transparent black and blends every color draw source-over.
 *
 * The opaque emission of the same figure is the regression reference: it keeps the RGBA8
 * linear intermediate, the caller's clear color, the unblended background and no alpha-one
 * fragment variant.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_output_contract(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);

    // Transparent emission.
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = _transparent_background_figure(scene);
    AT(figure != NULL);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    TransparentStreamFacts facts = {0};
    _transparent_stream_facts(stream, DVZ_FORMAT_R16G16B16A16_SFLOAT, &facts);
    AT(facts.working_texture_id != 0);
    AT(facts.first_pass_texture_id == facts.working_texture_id);
    AT(facts.first_pass_clears);
    AT(facts.clear_count > 0);
    AT(facts.nonzero_alpha_clear_count == 0);
    AT(facts.last_working_pass_index != UINT32_MAX);
    AT(facts.last_final_pass_index != UINT32_MAX);
    AT(facts.last_working_pass_index < facts.last_final_pass_index);
    AT(facts.working_pipeline_count > 0);
    AT(facts.working_blended_source_over_count == facts.working_pipeline_count);
    AT(facts.working_unblended_count == 0);
    AT(_stream_has_render_pipeline_label_part(stream, "_alpha1"));
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);

    // Opaque emission of the same figure keeps the established behavior.
    scene = dvz_scene();
    AT(scene != NULL);
    figure = _transparent_background_figure(scene);
    AT(figure != NULL);
    dvz_diagnostic_report_init(&report);
    cfg = _transparent_emit_config(false);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    TransparentStreamFacts float_facts = {0};
    _transparent_stream_facts(stream, DVZ_FORMAT_R16G16B16A16_SFLOAT, &float_facts);
    AT(float_facts.working_texture_id == 0);
    AT(float_facts.working_pipeline_count == 0);
    _transparent_stream_facts(stream, DVZ_FORMAT_R8G8B8A8_UNORM, &facts);
    AT(facts.working_pipeline_count > 0);
    // The background stays unblended; only the analytic point keeps segment coverage.
    AT(facts.working_unblended_count > 0);
    AT(facts.nonzero_alpha_clear_count > 0);
    AT(!_stream_has_render_pipeline_label_part(stream, "_alpha1"));
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Unknown emission flags are rejected before any stream is returned.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_rejects_unknown_flags(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = _transparent_background_figure(scene);
    AT(figure != NULL);
    DvzCapabilitySnapshot caps = _transparent_caps(true);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
    cfg.flags |= 1u << 7;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(stream == NULL);
    AT(dvz_diagnostic_report_count(&report) > 0);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Transparent output needs a float working target and says so when it is unavailable.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_requires_float_targets(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = _transparent_background_figure(scene);
    AT(figure != NULL);
    DvzCapabilitySnapshot caps = _transparent_caps(false);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(stream == NULL);
    AT(_transparent_report_contains(&report, "rgba16float"));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * The WGSL alpha-one constant is true only for OPAQUE draws of transparent emissions.
 *
 * The background keeps its authored partial alpha, so its fragment module stays false.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_wgsl_alpha_variant(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);
    for (uint32_t transparent = 0; transparent < 2; transparent++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = _transparent_background_figure(scene);
        AT(figure != NULL);
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzFramePlanEmitConfig cfg = _transparent_emit_config(transparent != 0);
        cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_WGSL;
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        AT(dvz_diagnostic_report_count(&report) == 0);
        AT(stream != NULL);
        const uint32_t on =
            _transparent_fragment_source_count(stream, "const DVZ_OPAQUE_ALPHA_ONE: bool = true;");
        const uint32_t off = _transparent_fragment_source_count(
            stream, "const DVZ_OPAQUE_ALPHA_ONE: bool = false;");
        if (transparent)
        {
            AT(on >= 1);
            AT(off >= 1);
        }
        else
        {
            AT(on == 0);
            AT(off >= 2);
        }
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Precompiled lookups append the alpha-one suffix after the legacy suffix, and the runtime GLSL
 * fallback carries the matching define.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_alpha_variant_shader_keys(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    for (uint32_t legacy = 0; legacy < 2; legacy++)
    {
        DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
        cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
        cfg.color_pipeline =
            legacy ? DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND : DVZ_COLOR_PIPELINE_LINEAR_SRGB;
        DvzDrp2CommandStream* stream = dvz_drp2_stream();
        AT(stream != NULL);
        tst_log_capture_begin(suite);
        AT(_emit_shader_spirv_variant(
            stream, 1, "FRAGMENT", "missing_test_shader_frag",
            "#version 450\nlayout(location = 0) out vec4 c;\nvoid main() { c = vec4(1.0); }\n",
            &cfg, true));
#if DVZ_HAS_PRECOMPILED_SHADERS
        AT(_captured_log_contains(
            suite, legacy ? "missing_test_shader_frag_legacy_alpha1"
                          : "missing_test_shader_frag_alpha1"));
#endif
        tst_log_capture_end(suite);
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, 0);
        AT(cmd != NULL && strcmp(cmd->u.create_shader_module.format, "glsl") == 0);
        AT(strstr(cmd->u.create_shader_module.code, "#define DVZ_OPAQUE_ALPHA_ONE 1") != NULL);
        AT((strstr(cmd->u.create_shader_module.code, "#define DVZ_LEGACY_SRGB_BLEND 1") != NULL) ==
           (legacy != 0));
        dvz_drp2_stream_destroy(stream);
    }
    return 0;
}



/**
 * MSAA alpha-to-coverage on analytic visuals is rejected in transparent output before any
 * stream is returned. The same figure works without alpha-to-coverage and in opaque output.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_rejects_alpha_to_coverage(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);
    // Rows: transparent, alpha-to-coverage, expected success.
    const bool cases[3][3] = {{true, true, false}, {true, false, true}, {false, true, true}};
    for (uint32_t c = 0; c < 3; c++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzMsaaDesc msaa = dvz_msaa_desc();
        msaa.sample_count = 4;
        msaa.alpha_to_coverage = cases[c][1];
        DvzFigure* figure = _transparent_figure(scene, &msaa);
        AT(figure != NULL);
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzFramePlanEmitConfig cfg = _transparent_emit_config(cases[c][0]);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        if (cases[c][2])
        {
            AT(stream != NULL);
            AT(dvz_diagnostic_report_count(&report) == 0);
            _test_scene_stream_destroy(stream);
        }
        else
        {
            AT(stream == NULL);
            AT(_transparent_report_contains(&report, "alpha-to-coverage"));
        }
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * A BGRA8 external target receives the single final normalization from the RGBA16F working
 * target, exactly as an RGBA8 target does.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_bgra_target(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = _transparent_background_figure(scene);
    AT(figure != NULL);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
    cfg.color_target_format = DVZ_FORMAT_B8G8R8A8_UNORM;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    TransparentStreamFacts facts = {0};
    _transparent_stream_facts(stream, DVZ_FORMAT_R16G16B16A16_SFLOAT, &facts);
    AT(facts.working_texture_id != 0);
    AT(facts.last_working_pass_index < facts.last_final_pass_index);
    uint32_t final_passes = 0;
    uint32_t bgra_pipelines = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL)
            continue;
        if (cmd->type == DVZ_DRP2_COMMAND_BEGIN_RENDER_PASS &&
            cmd->u.begin_render_pass.color_attachment_count > 0 &&
            cmd->u.begin_render_pass.color_attachments[0].texture_id == TRANSPARENT_TEST_TARGET_ID)
            final_passes++;
        if (cmd->type == DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE &&
            cmd->u.create_render_pipeline.color_target_count > 0 &&
            cmd->u.create_render_pipeline.color_targets[0].format == DVZ_FORMAT_B8G8R8A8_UNORM)
        {
            bgra_pipelines++;
            // Normalization replaces the destination; it never blends into it.
            AT(!cmd->u.create_render_pipeline.color_targets[0].blend_enabled);
        }
    }
    // Exactly one normalization pass writes the external target.
    AT(final_passes == 1);
    AT(bgra_pipelines == 1);
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Composite volumes write associated color, so transparent output blends them with ONE in the
 * OPAQUE and BLENDED alpha modes and never gives them the alpha-one variant. Additive volume
 * compositing does not attenuate the color below it, so it has no source-over form with a single
 * alpha that a later composite over the page could reproduce. It is rejected before any stream is
 * returned.
 * test_scene_volume_opaque_output_blend_routes covers opaque output.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_volume_associated_source(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);
    caps.supports_render_target_sampling = true;
    const DvzAlphaMode modes[2] = {DVZ_ALPHA_OPAQUE, DVZ_ALPHA_BLENDED};
    for (uint32_t m = 0; m < 2; m++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = _transparent_volume_figure(scene, modes[m], DVZ_BLEND_SOURCE_OVER);
        AT(figure != NULL);
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        AT(dvz_diagnostic_report_count(&report) == 0);
        AT(stream != NULL);
        AT(_stream_has_render_pipeline_label_part(stream, "vol_composite"));
        AT(!_stream_has_render_pipeline_label_part(stream, "_alpha1"));
        TransparentStreamFacts facts = {0};
        _transparent_stream_facts(stream, DVZ_FORMAT_R16G16B16A16_SFLOAT, &facts);
        AT(facts.working_unblended_count == 0);
        AT(_transparent_associated_source_count(stream) >= 1);
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }

    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = _transparent_volume_figure(scene, DVZ_ALPHA_BLENDED, DVZ_BLEND_ADDITIVE);
    AT(figure != NULL);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(stream == NULL);
    AT(_transparent_report_contains(&report, "volume compositing"));
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * The final output pass learns how finely the destination stores alpha. Integer destinations
 * write transparent black where alpha would round to zero; float destinations and opaque output
 * keep every value.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_alpha_quantization(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);
    // Rows: transparent, destination format, expected define.
    const struct
    {
        bool transparent;
        uint32_t format;
        const char* define;
    } cases[4] = {
        {true, DVZ_FORMAT_R8G8B8A8_UNORM, "#define DVZ_ALPHA_LEVELS 255\n"},
        {true, DVZ_FORMAT_B8G8R8A8_UNORM, "#define DVZ_ALPHA_LEVELS 255\n"},
        {true, DVZ_FORMAT_R16G16B16A16_SFLOAT, "#define DVZ_ALPHA_LEVELS 0\n"},
        {false, DVZ_FORMAT_R8G8B8A8_UNORM, "#define DVZ_ALPHA_LEVELS 0\n"},
    };
    for (uint32_t c = 0; c < 4; c++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = _transparent_background_figure(scene);
        AT(figure != NULL);
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzFramePlanEmitConfig cfg = _transparent_emit_config(cases[c].transparent);
        cfg.color_target_format = cases[c].format;
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        AT(dvz_diagnostic_report_count(&report) == 0);
        AT(stream != NULL);
        AT(_transparent_fragment_source_count(stream, cases[c].define) == 1);
        AT(_transparent_fragment_source_count(stream, "DVZ_ALPHA_LEVELS > 0") == 1);
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }
    return 0;
}



/**
 * Associated policies accept only typed built-in fragments with a known output convention.
 *
 * A fragment without a built-in identity, such as a constant half-alpha shader, cannot promise
 * alpha 1 times coverage, so ASSOCIATED_OPAQUE rejects it with a diagnostic. Ordinary blending
 * does not depend on that contract. ASSOCIATED_SOURCE and ASSOCIATED_ADDITIVE accept only the
 * volume composite fragment.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_shader_contract(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzSceneVisualShaderDesc custom = {0};
    dvz_strlcpy(custom.fragment_key, "custom_half_alpha_frag", sizeof(custom.fragment_key));
    custom.fragment_glsl = "#version 450\nlayout(location = 0) out vec4 c;\n"
                           "void main() { c = vec4(1.0, 0.0, 0.0, 0.5); }\n";
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    AT(!_runtime_associated_shader_validate(
        &custom, DVZ_SCENE_BLEND_POLICY_ASSOCIATED_OPAQUE, &report));
    AT(_transparent_report_contains(&report, "alpha-one coverage contract"));
    AT(_transparent_report_contains(&report, "custom_half_alpha_frag"));
    dvz_diagnostic_report_init(&report);
    AT(!_runtime_associated_shader_validate(
        &custom, DVZ_SCENE_BLEND_POLICY_ASSOCIATED_SOURCE, &report));
    AT(_transparent_report_contains(&report, "volume composite"));
    dvz_diagnostic_report_init(&report);
    AT(!_runtime_associated_shader_validate(
        &custom, DVZ_SCENE_BLEND_POLICY_ASSOCIATED_ADDITIVE, &report));
    AT(_transparent_report_contains(&report, "associated additive"));
    AT(_transparent_report_contains(&report, "volume composite"));
    dvz_diagnostic_report_init(&report);
    AT(_runtime_associated_shader_validate(&custom, DVZ_SCENE_BLEND_POLICY_SOURCE_OVER, &report));
    dvz_diagnostic_report_init(&report);
    AT(_runtime_associated_shader_validate(&custom, DVZ_SCENE_BLEND_POLICY_ADDITIVE, &report));
    AT(dvz_diagnostic_report_count(&report) == 0);

    // Rows: built-in fragment, accepted by ASSOCIATED_OPAQUE, accepted by ASSOCIATED_SOURCE and
    // ASSOCIATED_ADDITIVE.
    const struct
    {
        DvzSceneBuiltinShader shader;
        bool opaque;
        bool source;
    } cases[6] = {
        {DVZ_SCENE_BUILTIN_SHADER_POINT, true, false},
        {DVZ_SCENE_BUILTIN_SHADER_PRIMITIVE, true, false},
        {DVZ_SCENE_BUILTIN_SHADER_TEXTURE, false, false},
        {DVZ_SCENE_BUILTIN_SHADER_FIXTURE, false, false},
        {DVZ_SCENE_BUILTIN_SHADER_SPHERE_A2C, false, false},
        {DVZ_SCENE_BUILTIN_SHADER_VOLUME_COMPOSITE, false, true},
    };
    for (uint32_t c = 0; c < 6; c++)
    {
        DvzSceneVisualShaderDesc shader = {0};
        _scene_shader_desc_set_builtin(&shader, cases[c].shader);
        AT(shader.has_fragment_builtin);
        dvz_diagnostic_report_init(&report);
        AT(_runtime_associated_shader_validate(
               &shader, DVZ_SCENE_BLEND_POLICY_ASSOCIATED_OPAQUE, &report) == cases[c].opaque);
        dvz_diagnostic_report_init(&report);
        AT(_runtime_associated_shader_validate(
               &shader, DVZ_SCENE_BLEND_POLICY_ASSOCIATED_SOURCE, &report) == cases[c].source);
        dvz_diagnostic_report_init(&report);
        AT(_runtime_associated_shader_validate(
               &shader, DVZ_SCENE_BLEND_POLICY_ASSOCIATED_ADDITIVE, &report) == cases[c].source);
    }
    return 0;
}



/**
 * Legacy transparent output keeps sRGB-encoded associated working color and says so in its
 * product contracts. Emission succeeds without diagnostics, and the final pass unassociates the
 * encoded RGB without encoding it again.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_legacy_encoding(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = _transparent_background_figure(scene);
    AT(figure != NULL);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
    cfg.color_pipeline = DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND;
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    AT(_transparent_fragment_source_count(
           stream, "#define DVZ_UNASSOCIATE 1\n#define DVZ_DECODE 0\n#define DVZ_ENCODE 0\n") ==
       1);
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Opaque output converts color exactly once for every pipeline and external target format.
 *
 * Linear output into a display UNORM target encodes in the final pass. Legacy output keeps
 * sRGB-encoded RGB: it writes a display UNORM target directly, and any other target (a linear
 * float target that the host encodes, or an sRGB target that the hardware encodes) gets a final
 * pass that decodes it. Float and sRGB targets need no final pass for linear output.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_opaque_emit_final_pass_encoding(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    // Rows: pipeline, target format, expected final pass, decode, encode.
    const struct
    {
        bool legacy;
        DvzFormat format;
        bool final_pass;
        bool decode;
        bool encode;
    } cases[8] = {
        {false, DVZ_FORMAT_R8G8B8A8_UNORM, true, false, true},
        {false, DVZ_FORMAT_B8G8R8A8_UNORM, true, false, true},
        {false, DVZ_FORMAT_R16G16B16A16_SFLOAT, false, false, false},
        {false, DVZ_FORMAT_R8G8B8A8_SRGB, false, false, false},
        {true, DVZ_FORMAT_R8G8B8A8_UNORM, false, false, false},
        {true, DVZ_FORMAT_B8G8R8A8_UNORM, false, false, false},
        {true, DVZ_FORMAT_R16G16B16A16_SFLOAT, true, true, false},
        {true, DVZ_FORMAT_R8G8B8A8_SRGB, true, true, false},
    };
    for (uint32_t wgsl = 0; wgsl < 2; wgsl++)
    {
        for (uint32_t c = 0; c < 8; c++)
        {
            DvzCapabilitySnapshot caps = _transparent_caps(true);
            DvzScene* scene = dvz_scene();
            AT(scene != NULL);
            DvzFigure* figure = _transparent_background_figure(scene);
            AT(figure != NULL);
            DvzDiagnosticReport report;
            dvz_diagnostic_report_init(&report);
            DvzFramePlanEmitConfig cfg = _transparent_emit_config(false);
            cfg.shader_format = wgsl ? DVZ_SCENE_SHADER_FORMAT_WGSL : DVZ_SCENE_SHADER_FORMAT_GLSL;
            cfg.color_target_format = cases[c].format;
            cfg.color_pipeline = cases[c].legacy ? DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND
                                                 : DVZ_COLOR_PIPELINE_LINEAR_SRGB;
            DvzDrp2CommandStream* stream =
                _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
            AT(dvz_diagnostic_report_count(&report) == 0);
            AT(stream != NULL);
            char needle[160];
            if (wgsl)
                snprintf(
                    needle, sizeof(needle),
                    "const DVZ_UNASSOCIATE: bool = false;\nconst DVZ_DECODE: bool = %s;\n"
                    "const DVZ_ENCODE: bool = %s;\n",
                    cases[c].decode ? "true" : "false", cases[c].encode ? "true" : "false");
            else
                snprintf(
                    needle, sizeof(needle),
                    "#define DVZ_UNASSOCIATE 0\n#define DVZ_DECODE %u\n#define DVZ_ENCODE %u\n",
                    cases[c].decode ? 1u : 0u, cases[c].encode ? 1u : 0u);
            const char* any = wgsl ? "const DVZ_UNASSOCIATE: bool" : "#define DVZ_UNASSOCIATE";
            AT(_transparent_fragment_source_count(stream, any) == (cases[c].final_pass ? 1u : 0u));
            if (cases[c].final_pass)
                AT(_transparent_fragment_source_count(stream, needle) == 1);
            _test_scene_stream_destroy(stream);
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}



/**
 * Opaque output blends BLENDED composite volumes with associated factors and keeps OPAQUE
 * volumes and other additive visuals unchanged.
 *
 * The volume fragment writes associated RGBA. With SRC_ALPHA the color would be scaled by its
 * opacity twice, so BLENDED source-over uses ONE / ONE_MINUS_SRC_ALPHA in both color pipelines
 * and when the volume also feeds volume occlusion. BLENDED additive uses ONE / ONE for color and
 * keeps the ADDITIVE alpha factors ONE / ONE_MINUS_SRC_ALPHA in both color pipelines. OPAQUE
 * volumes keep their unblended replace. An additive point in the same panel as an additive volume
 * keeps the straight-color SRC_ALPHA / ONE factors.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_volume_opaque_output_blend_routes(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);
    caps.supports_render_target_sampling = true;
    caps.render_target_format_r16float = true;
    caps.max_color_attachments = 2;
    // Rows: alpha mode, blend mode, legacy pipeline.
    const struct
    {
        DvzAlphaMode alpha;
        DvzBlendMode blend;
        bool legacy;
    } cases[5] = {
        {DVZ_ALPHA_BLENDED, DVZ_BLEND_SOURCE_OVER, false},
        {DVZ_ALPHA_BLENDED, DVZ_BLEND_SOURCE_OVER, true},
        {DVZ_ALPHA_OPAQUE, DVZ_BLEND_SOURCE_OVER, false},
        {DVZ_ALPHA_BLENDED, DVZ_BLEND_ADDITIVE, false},
        {DVZ_ALPHA_BLENDED, DVZ_BLEND_ADDITIVE, true},
    };
    for (uint32_t c = 0; c < 5; c++)
    {
        DvzScene* scene = dvz_scene();
        AT(scene != NULL);
        DvzFigure* figure = _transparent_volume_figure(scene, cases[c].alpha, cases[c].blend);
        AT(figure != NULL);
        DvzDiagnosticReport report;
        dvz_diagnostic_report_init(&report);
        DvzFramePlanEmitConfig cfg = _transparent_emit_config(false);
        if (cases[c].legacy)
            cfg.color_pipeline = DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND;
        DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
        AT(dvz_diagnostic_report_count(&report) == 0);
        AT(stream != NULL);
        const DvzDrp2ColorTarget* target = _transparent_volume_pipeline_target(stream);
        AT(target != NULL);
        AT(!_stream_has_render_pipeline_label_part(stream, "_alpha1"));
        if (cases[c].alpha == DVZ_ALPHA_OPAQUE)
        {
            AT(!target->blend_enabled);
            AT(_transparent_associated_source_count(stream) == 0);
        }
        else if (cases[c].blend == DVZ_BLEND_ADDITIVE)
        {
            AT(_transparent_target_is_associated_additive(target));
            AT(!_transparent_target_is_straight_additive(target));
            AT(_transparent_associated_source_count(stream) == 0);
        }
        else
        {
            AT(_transparent_target_is_associated_source(target));
            AT(!_transparent_target_is_source_over(target));
        }
        _test_scene_stream_destroy(stream);
        dvz_scene_destroy(scene);
    }

    // A BLENDED composite volume that also feeds volume occlusion keeps its depth-only passes
    // and blends its color draw as associated source-over.
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzPanel* panel = NULL;
    DvzVisual* volume = NULL;
    DvzFigure* figure = _transparent_volume_figure_ex(
        scene, DVZ_ALPHA_BLENDED, DVZ_BLEND_SOURCE_OVER, &panel, &volume);
    AT(figure != NULL && panel != NULL && volume != NULL);
    AT(dvz_panel_set_volume_occluder(
           panel, volume,
           &(DvzVolumeOcclusionDesc){
               DVZ_STRUCT_INIT_FIELDS(DvzVolumeOcclusionDesc),
               .enabled = true,
               .alpha_threshold = 0.005f,
               .fade_distance = 0.02f,
               .occluded_alpha = 0.05f,
           }) == 0);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = _transparent_emit_config(false);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    const DvzDrp2ColorTarget* target = _transparent_volume_pipeline_target(stream);
    AT(target != NULL && _transparent_target_is_associated_source(target));
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);

    // An additive point keeps straight-color ADDITIVE next to an additive volume.
    scene = dvz_scene();
    AT(scene != NULL);
    panel = NULL;
    figure = _transparent_volume_figure_ex(
        scene, DVZ_ALPHA_BLENDED, DVZ_BLEND_ADDITIVE, &panel, NULL);
    AT(figure != NULL && panel != NULL);
    DvzVisual* point = dvz_point(scene, 0);
    AT(point != NULL);
    vec3 point_position[1] = {{0.0f, 0.0f, 0.0f}};
    DvzColor point_color = {0, 255, 0, 128};
    float point_size = 12.0f;
    AT(dvz_visual_set_data(point, "position", point_position, 1) == 0);
    AT(dvz_visual_set_data(point, "color", &point_color, 1) == 0);
    AT(dvz_visual_set_data(point, "size", &point_size, 1) == 0);
    AT(dvz_visual_set_alpha_mode(point, DVZ_ALPHA_BLENDED) == DVZ_OK);
    AT(dvz_visual_set_blend_mode(point, DVZ_BLEND_ADDITIVE) == DVZ_OK);
    AT(dvz_panel_add_visual(panel, point, NULL) == 0);
    dvz_diagnostic_report_init(&report);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    target = _transparent_volume_pipeline_target(stream);
    AT(target != NULL && _transparent_target_is_associated_additive(target));
    target = _transparent_pipeline_target(stream, "_pipe_point");
    AT(target != NULL && _transparent_target_is_straight_additive(target));
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Count bind groups that sample a texture id.
 *
 * @param stream emitted command stream
 * @param texture_id sampled texture id
 * @return number of bind groups with a texture entry for that id
 */
static uint32_t
_transparent_bind_group_count(const DvzDrp2CommandStream* stream, uint64_t texture_id)
{
    ANN(stream);
    uint32_t count = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_CREATE_BIND_GROUP)
            continue;
        for (uint32_t j = 0; j < cmd->u.create_bind_group.entry_count; j++)
        {
            const DvzDrp2BindGroupEntry* entry = &cmd->u.create_bind_group.entries[j];
            if (entry->resource_kind == DVZ_DRP2_BINDING_RESOURCE_TEXTURE &&
                entry->resource_id == texture_id)
            {
                count++;
                break;
            }
        }
    }
    return count;
}



/**
 * Return the extent of the last texture creation for an id.
 *
 * @param stream emitted command stream
 * @param texture_id texture id
 * @param out_width output width, zero when the texture is not created
 * @param out_height output height, zero when the texture is not created
 */
static void _transparent_created_extent(
    const DvzDrp2CommandStream* stream, uint64_t texture_id, uint32_t* out_width,
    uint32_t* out_height)
{
    ANN(stream);
    ANN(out_width);
    ANN(out_height);
    *out_width = 0;
    *out_height = 0;
    for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
    {
        const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
        if (cmd != NULL && cmd->type == DVZ_DRP2_COMMAND_CREATE_TEXTURE &&
            cmd->u.create_texture.id == texture_id)
        {
            *out_width = cmd->u.create_texture.width;
            *out_height = cmd->u.create_texture.height;
        }
    }
}



/**
 * A resize recreates the working target and the final pass bind group that samples it.
 *
 * The working target keeps its id when it is recreated at a new size. Runtimes that destroy the
 * dependent bind group with the old texture, such as the browser runtime, need a new bind group in
 * the same stream. An unchanged size reuses both.
 *
 * @param suite the test context
 * @param item the test case
 * @return zero on success
 */
int test_scene_transparent_emit_resize_rebinds_final_pass(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzCapabilitySnapshot caps = _transparent_caps(true);
    DvzScene* scene = dvz_scene();
    AT(scene != NULL);
    DvzFigure* figure = _transparent_background_figure(scene);
    AT(figure != NULL);
    DvzDiagnosticReport report;
    dvz_diagnostic_report_init(&report);
    DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
    DvzDrp2CommandStream* stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    TransparentStreamFacts facts = {0};
    _transparent_stream_facts(stream, DVZ_FORMAT_R16G16B16A16_SFLOAT, &facts);
    uint64_t working_id = facts.working_texture_id;
    AT(working_id != 0);
    AT(_transparent_bind_group_count(stream, working_id) == 1);
    _test_scene_stream_destroy(stream);

    // Same size: the retained texture and bind group are reused.
    dvz_diagnostic_report_init(&report);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    uint32_t width = 0;
    uint32_t height = 0;
    _transparent_created_extent(stream, working_id, &width, &height);
    AT(width == 0);
    AT(_transparent_bind_group_count(stream, working_id) == 0);
    _test_scene_stream_destroy(stream);

    // New size: the texture is recreated under the same id and the bind group follows it.
    const uint32_t resized = TRANSPARENT_TEST_SIZE + 16;
    AT(dvz_figure_resize(figure, resized, resized) == DVZ_OK);
    cfg.target_width = resized;
    cfg.target_height = resized;
    dvz_diagnostic_report_init(&report);
    stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
    AT(dvz_diagnostic_report_count(&report) == 0);
    AT(stream != NULL);
    _transparent_created_extent(stream, working_id, &width, &height);
    AT(width == resized);
    AT(height == resized);
    AT(_transparent_bind_group_count(stream, working_id) == 1);
    _test_scene_stream_destroy(stream);
    dvz_scene_destroy(scene);
    return 0;
}



/**
 * Reject authored additive color in transparent exports while retaining ordinary blending.
 *
 * @param suite test context
 * @param item test case
 * @return zero on success
 */
int test_scene_transparent_emit_rejects_additive_color(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;
    DvzCapabilitySnapshot caps = _transparent_caps(true);
    for (uint32_t family = 0; family < 2; family++)
    {
        for (uint32_t legacy = 0; legacy < 2; legacy++)
        {
            DvzScene* scene = dvz_scene();
            AT(scene != NULL);
            DvzFigure* figure = dvz_figure(scene, 64, 64, 0);
            AT(figure != NULL);
            DvzPanel* panel = dvz_panel_full(figure);
            AT(panel != NULL);
            DvzVisual* visual = family == 0 ? dvz_point(scene, 0) : dvz_mesh(scene, 0);
            AT(visual != NULL);
            vec3 positions[3] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {0, .5f, 0}};
            DvzColor colors[3] = {{255, 0, 0, 128}, {255, 0, 0, 128}, {255, 0, 0, 128}};
            uint32_t count = family == 0 ? 1 : 3;
            AT(dvz_visual_set_data(visual, "position", positions, count) == DVZ_OK);
            AT(dvz_visual_set_data(visual, "color", colors, count) == DVZ_OK);
            if (family == 0)
            {
                float size = 12.0f;
                AT(dvz_visual_set_data(visual, "size", &size, 1) == DVZ_OK);
            }
            AT(dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_BLENDED) == DVZ_OK);
            AT(dvz_visual_set_blend_mode(visual, DVZ_BLEND_ADDITIVE) == DVZ_OK);
            AT(dvz_panel_add_visual(panel, visual, NULL) == DVZ_OK);
            DvzFramePlanEmitConfig cfg = _transparent_emit_config(true);
            cfg.color_pipeline =
                legacy ? DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND : DVZ_COLOR_PIPELINE_LINEAR_SRGB;
            DvzDiagnosticReport report = {0};
            dvz_diagnostic_report_init(&report);
            DvzDrp2CommandStream* stream =
                _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
            // Straight source-over export cannot preserve an additive draw over a new backdrop.
            AT(stream == NULL);
            AT(_transparent_report_contains(&report, "additive"));

            // A rejected export must not poison ordinary output or change its additive factors.
            cfg.flags = DVZ_FRAME_PLAN_EMIT_NONE;
            dvz_diagnostic_report_init(&report);
            stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
            AT(stream != NULL && dvz_diagnostic_report_count(&report) == 0);
            bool found = false;
            for (uint32_t i = 0; i < dvz_drp2_stream_count(stream); i++)
            {
                const DvzDrp2Command* cmd = dvz_drp2_stream_get(stream, i);
                if (cmd == NULL || cmd->type != DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE ||
                    cmd->u.create_render_pipeline.color_target_count == 0)
                    continue;
                const DvzDrp2ColorTarget* target = &cmd->u.create_render_pipeline.color_targets[0];
                if (target->blend_enabled &&
                    target->dst_color_blend_factor == DVZ_BLEND_FACTOR_ONE)
                {
                    AT(target->src_color_blend_factor == DVZ_BLEND_FACTOR_SRC_ALPHA);
                    AT(target->src_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE);
                    AT(target->dst_alpha_blend_factor == DVZ_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
                    found = true;
                }
            }
            AT(found);
            _test_scene_stream_destroy(stream);

            // OPAQUE ignores its retained blend mode, so the effective export is supported.
            AT(dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_OPAQUE) == DVZ_OK);
            cfg.flags = DVZ_FRAME_PLAN_EMIT_TRANSPARENT;
            dvz_diagnostic_report_init(&report);
            stream = _test_scene_emit_stream_ex(figure, &caps, &report, &cfg);
            AT(stream != NULL && dvz_diagnostic_report_count(&report) == 0);
            _test_scene_stream_destroy(stream);
            dvz_scene_destroy(scene);
        }
    }
    return 0;
}
