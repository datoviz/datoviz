/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene common bind group helpers                                                              */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_frame_plan_runtime_internal.h"
#include "_scene_common_bindings.h"
#include "_scene_shader_abi.h"
#include "datoviz/controller/panzoom.h"
#include "datoviz/drp2.h"
#include "datoviz/drp2/stream.h"
#include "datoviz/math/_cglm.h"
#include "frame_plan/emit.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Create the shared scene-common bind group layout.
 *
 * @param stream the DRP2 command stream
 * @param id the bind group layout id
 * @return whether the command was appended
 */
static bool _create_common_bind_group_layout(DvzDrp2CommandStream* stream, uint64_t id)
{
    ANN(stream);

    const uint32_t visibility =
        DVZ_DRP2_SHADER_STAGE_VERTEX | DVZ_DRP2_SHADER_STAGE_FRAGMENT;
    DvzDrp2BindGroupLayoutEntry entries[2] = {
        {
            .binding = DVZ_SCENE_SHADER_BINDING_COMMON_MVP,
            .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
            .visibility = visibility,
        },
        {
            .binding = DVZ_SCENE_SHADER_BINDING_COMMON_VIEWPORT,
            .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
            .visibility = visibility,
        },
    };
    return dvz_drp2_stream_create_bind_group_layout_entries(stream, id, 2, entries);
}



/**
 * Fill a viewport uniform from a normalized render rectangle.
 *
 * @param render the render node
 * @param desc normalized render rectangle
 * @param out the output viewport uniform
 */
static void _viewport_uniform_from_desc(
    const DvzFramePlanNode* render, const DvzPanelDesc* desc, DvzSceneViewportUniform* out)
{
    ANN(render);
    ANN(desc);
    ANN(out);
    float target_width = 1.0f;
    float target_height = 1.0f;
    if (render->u.render.has_viewport && render->u.render.desc.width > 0.0f &&
        render->u.render.desc.height > 0.0f)
    {
        target_width = render->u.render.viewport.width / render->u.render.desc.width;
        target_height = render->u.render.viewport.height / render->u.render.desc.height;
    }
    out->x = desc->x * target_width;
    out->y = desc->y * target_height;
    out->width = desc->width * target_width;
    out->height = desc->height * target_height;
}



/**
 * Fill the viewport uniform from a render node and viewport selection.
 *
 * @param render the render node
 * @param selection viewport rectangle selection
 * @param out the output viewport uniform
 */
static void _viewport_uniform_from_render(
    const DvzFramePlanNode* render, DvzFramePlanViewportRect selection,
    DvzSceneViewportUniform* out)
{
    ANN(render);
    ANN(out);
    if (selection == DVZ_FRAME_PLAN_VIEWPORT_PLOT && render->u.render.has_plot_desc)
    {
        _viewport_uniform_from_desc(render, &render->u.render.plot_desc, out);
        return;
    }
    if (selection == DVZ_FRAME_PLAN_VIEWPORT_TARGET)
    {
        out->x = 0.0f;
        out->y = 0.0f;
        out->width = render->u.render.has_viewport && render->u.render.desc.width > 0.0f
                         ? render->u.render.viewport.width / render->u.render.desc.width
                         : 1.0f;
        out->height = render->u.render.has_viewport && render->u.render.desc.height > 0.0f
                          ? render->u.render.viewport.height / render->u.render.desc.height
                          : 1.0f;
        return;
    }
    if (render->u.render.has_viewport)
    {
        *out = render->u.render.viewport;
        return;
    }
    out->x = render->u.render.desc.x;
    out->y = render->u.render.desc.y;
    out->width = render->u.render.desc.width;
    out->height = render->u.render.desc.height;
}



/**
 * Fill the identity MVP used by fixed-controller visuals.
 *
 * @param out the output MVP
 */
static void _identity_mvp(DvzMVP* out)
{
    ANN(out);
    dvz_memset(out, sizeof(DvzMVP), 0, sizeof(DvzMVP));
    glm_mat4_identity(out->model);
    glm_mat4_identity(out->view);
    glm_mat4_identity(out->proj);
    out->time = 0.0f;
    out->flags = 0;
}



/**
 * Copy an MVP into a deterministic uniform payload with zeroed padding.
 *
 * @param dst the destination MVP
 * @param src the source MVP
 */
static void _mvp_uniform_copy(DvzMVP* dst, const DvzMVP* src)
{
    ANN(dst);
    ANN(src);

    dvz_memset(dst, sizeof(DvzMVP), 0, sizeof(DvzMVP));
    dvz_memcpy(dst->model, sizeof(dst->model), src->model, sizeof(src->model));
    dvz_memcpy(dst->view, sizeof(dst->view), src->view, sizeof(src->view));
    dvz_memcpy(dst->proj, sizeof(dst->proj), src->proj, sizeof(src->proj));
    dst->time = src->time;
    dst->flags = src->flags;
}



/* Extended viewport uniform of polar-clipped draws (polar_clip.glsl): the raster viewport, then the
 * attachment pixel -> projected plane affine and the drawn annular sector. */
typedef struct DvzScenePolarViewportUniform
{
    DvzSceneViewportUniform rect;
    float affine[4]; /* m00, m01, m10, m11 */
    float offset[4]; /* t0, t1, rho_in, rho_view */
    float sector[4]; /* theta0, extent, full, 0 */
} DvzScenePolarViewportUniform;



/**
 * Fill the polar clip fields of an extended viewport uniform for one attachment.
 *
 * The metadata maps figure fractions (y down) to the projected plane; attachment pixels map to
 * figure fractions through the attachment origin in the global framebuffer grid.
 *
 * @param meta the visual metadata (polar_clip set)
 * @param cfg emission configuration carrying the global target extent
 * @param raster_target actual attachment facts
 * @param out the uniform, rect already set
 */
static void _polar_viewport_uniform(
    const DvzFramePlanVisualMeta* meta, const DvzFramePlanEmitConfig* cfg,
    DvzSceneRasterTarget raster_target, DvzScenePolarViewportUniform* out)
{
    ANN(meta);
    ANN(out);
    uint32_t tw = 0, th = 0;
    _scene_raster_emit_extent(cfg, &tw, &th);
    const double sx = tw > 0 ? (double)tw : 1.0;
    const double sy = th > 0 ? (double)th : 1.0;
    const double ox = (double)raster_target.origin_x;
    const double oy = (double)raster_target.origin_y;
    const double(*m)[3] = meta->polar_fig_to_uv;
    for (uint32_t r = 0; r < 2; r++)
    {
        out->affine[2 * r + 0] = (float)(m[r][0] / sx);
        out->affine[2 * r + 1] = (float)(m[r][1] / sy);
        out->offset[r] = (float)(m[r][0] * ox / sx + m[r][1] * oy / sy + m[r][2]);
    }
    out->offset[2] = (float)meta->polar_region[0];
    out->offset[3] = (float)meta->polar_region[1];
    out->sector[0] = (float)meta->polar_region[2];
    out->sector[1] = (float)meta->polar_region[3];
    out->sector[2] = meta->polar_full ? 1.0f : 0.0f;
    out->sector[3] = 0.0f;
}



/**
 * Resolve one scene-common bind group for a panel/controller-mode pair.
 *
 * @param emitter the persistent emitter
 * @param stream the DRP2 command stream
 * @param render the render node
 * @param common_bgl_id the shared common bind group layout id
 * @param mode_tag the controller mode tag
 * @param viewport_rect viewport rectangle selection
 * @param fixed whether the MVP should be identity
 * @param mvp_flags extra MVP flags to OR into the uploaded uniform
 * @param override_mvp optional visual MVP override
 * @param override_viewport optional effective raster viewport
 * @param polar optional polar clip uniform (rect overwritten): binds the extended viewport
 * @param out_bg_id the resolved bind group id
 * @return whether the common bind group was resolved
 */
static bool _resolve_common_set(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    uint64_t common_bgl_id, const char* mode_tag, DvzFramePlanViewportRect viewport_rect,
    bool fixed, uint32_t mvp_flags, const DvzMVP* override_mvp,
    const DvzSceneViewportUniform* override_viewport, DvzScenePolarViewportUniform* polar,
    uint64_t* out_bg_id)
{
    ANN(emitter);
    ANN(stream);
    ANN(render);
    ANN(mode_tag);
    ANN(out_bg_id);

    *out_bg_id = 0;

    char mvp_buf_key[256], viewport_buf_key[256], bg_key[256];
    const char* viewport_tag =
        viewport_rect == DVZ_FRAME_PLAN_VIEWPORT_PLOT     ? "plot" :
        viewport_rect == DVZ_FRAME_PLAN_VIEWPORT_TARGET   ? "target" :
                                                            "panel";
    // Polar-clipped draws bind their own extended viewport buffer and bind group.
    const char* polar_tag = polar != NULL ? "_pc" : "";
    const uint64_t viewport_size =
        polar != NULL ? sizeof(DvzScenePolarViewportUniform) : sizeof(DvzSceneViewportUniform);
    dvz_snprintf(
        mvp_buf_key, sizeof(mvp_buf_key), "_common_mvp_buf_%s_%s_%s%s",
        render->u.render.panel_id, mode_tag, viewport_tag, polar_tag);
    dvz_snprintf(
        viewport_buf_key, sizeof(viewport_buf_key), "_common_viewport_buf_%s_%s_%s%s",
        render->u.render.panel_id, mode_tag, viewport_tag, polar_tag);
    dvz_snprintf(
        bg_key, sizeof(bg_key), "_common_bg_%s_%s_%s%s", render->u.render.panel_id, mode_tag,
        viewport_tag, polar_tag);

    bool is_new = false;
    uint32_t usage = DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE |
                     DVZ_DRP2_BUFFER_USAGE_COPY_DST;

    uint64_t mvp_buf_id = _obj_id(emitter, mvp_buf_key, &is_new);
    if (mvp_buf_id == 0)
        return false;
    bool mvp_buf_new = is_new;
    if (mvp_buf_new && !dvz_drp2_stream_create_buffer(
                           stream, mvp_buf_id, sizeof(DvzMVP), usage))
        return false;

    uint64_t viewport_buf_id = _obj_id(emitter, viewport_buf_key, &is_new);
    if (viewport_buf_id == 0)
        return false;
    bool viewport_buf_new = is_new;
    if (viewport_buf_new &&
        !dvz_drp2_stream_create_buffer(stream, viewport_buf_id, viewport_size, usage))
        return false;

    uint64_t bg_id = _obj_id(emitter, bg_key, &is_new);
    if (bg_id == 0)
        return false;
    if (is_new)
    {
        DvzDrp2BindGroupEntry entries[2] = {
            {
                .binding = DVZ_SCENE_SHADER_BINDING_COMMON_MVP,
                .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
                .resource_id = mvp_buf_id,
                .offset = 0,
                .size = sizeof(DvzMVP),
            },
            {
                .binding = DVZ_SCENE_SHADER_BINDING_COMMON_VIEWPORT,
                .binding_type = DVZ_DRP2_BINDING_TYPE_UNIFORM_BUFFER,
                .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
                .resource_id = viewport_buf_id,
                .offset = 0,
                .size = viewport_size,
            },
        };
        if (!dvz_drp2_stream_create_bind_group_entries(
                stream, bg_id, common_bgl_id, 2, entries))
            return false;
    }

    /* The command stream copies write-buffer payloads on record, so these uniforms are built
       fresh per emission as locals rather than kept in per-panel emitter scratch. */
    DvzMVP local_identity = {0};
    const DvzMVP* mvp_src = &render->u.render.apply_mvp;
    if (override_mvp != NULL)
        mvp_src = override_mvp;
    else if (fixed || !render->u.render.has_mvp)
    {
        _identity_mvp(&local_identity);
        mvp_src = &local_identity;
    }
    DvzMVP local_mvp = {0};
    _mvp_uniform_copy(&local_mvp, mvp_src);
    local_mvp.flags |= mvp_flags;

    DvzSceneViewportUniform local_viewport = {0};
    if (override_viewport != NULL)
        local_viewport = *override_viewport;
    else
        _viewport_uniform_from_render(render, viewport_rect, &local_viewport);

    if (!dvz_drp2_stream_write_buffer_bytes(
            stream, mvp_buf_id, 0, sizeof(DvzMVP), &local_mvp))
        return false;
    if (polar != NULL)
    {
        polar->rect = local_viewport;
        if (!dvz_drp2_stream_write_buffer_bytes(
                stream, viewport_buf_id, 0, sizeof(DvzScenePolarViewportUniform), polar))
            return false;
    }
    else if (!dvz_drp2_stream_write_buffer_bytes(
                 stream, viewport_buf_id, 0, sizeof(DvzSceneViewportUniform), &local_viewport))
        return false;

    *out_bg_id = bg_id;
    return true;
}



/**
 * Resolve common bind groups needed by all visuals in one panel render pass.
 *
 * @param emitter the persistent emitter
 * @param stream the DRP2 command stream
 * @param render the render node for one panel
 * @param out_bgl_id the shared common bind group layout id
 * @param out_apply_bg_id the panel apply-common bind group id
 * @param out_fixed_bg_id the panel fixed-common bind group id
 * @param out_isotropic_bg_id the panel isotropic-local apply-common bind group id
 * @return whether the common bindings were resolved
 */
bool _scene_common_bindings_resolve_panel_sets(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    uint64_t* out_bgl_id, uint64_t* out_apply_bg_id, uint64_t* out_fixed_bg_id,
    uint64_t* out_isotropic_bg_id)
{
    ANN(emitter);
    ANN(stream);
    ANN(render);
    ANN(out_bgl_id);
    ANN(out_apply_bg_id);
    ANN(out_fixed_bg_id);
    ANN(out_isotropic_bg_id);

    *out_bgl_id = 0;
    *out_apply_bg_id = 0;
    *out_fixed_bg_id = 0;
    *out_isotropic_bg_id = 0;

    bool ok = true;
    bool is_new = false;

    /* Common bind group infrastructure: one BGL shared across all panels. */
    uint64_t common_bgl_id = _obj_id(emitter, "_bgl_scene_common", &is_new);
    if (common_bgl_id == 0)
        return false;
    if (is_new)
        ok = ok && _create_common_bind_group_layout(stream, common_bgl_id);

    if (!ok)
        return false;
    *out_bgl_id = common_bgl_id;
    return true;
}



/**
 * Resolve the common bind group for one visual-specific draw.
 *
 * @param emitter the persistent emitter
 * @param stream the DRP2 command stream
 * @param render the render node
 * @param provider typed work provider owning the draw
 * @param visual_index index in render->visuals
 * @param common_bgl_id the shared common bind group layout id
 * @param viewport_rect viewport rectangle selection
 * @param cfg emission configuration carrying target extent
 * @param raster_target actual attachment dimensions and coordinate convention
 * @param out_bg_id resolved bind group id
 * @return whether the common bind group was resolved
 */
bool _scene_common_bindings_resolve_visual_set(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    DvzSceneWorkProviderKey provider, uint32_t visual_index, uint64_t common_bgl_id,
    DvzFramePlanViewportRect viewport_rect, const DvzFramePlanEmitConfig* cfg,
    DvzSceneRasterTarget raster_target, uint64_t* out_bg_id)
{
    ANN(emitter);
    ANN(stream);
    ANN(render);
    ANN(out_bg_id);
    if (visual_index >= render->u.render.visual_count)
    {
        *out_bg_id = 0;
        return false;
    }

    DvzControllerMode mode = render->u.render.controller_modes[visual_index];
    const char* mode_tag = mode == DVZ_CONTROLLER_FIXED                    ? "fixed" :
                           mode == DVZ_CONTROLLER_APPLY_ISOTROPIC_LOCAL    ? "apply_iso" :
                           mode == DVZ_CONTROLLER_APPLY_VIEW_PROJ          ? "view_proj" :
                                                                              "apply";
    const char* visual_id = render->u.render.visuals[visual_index];
    if (visual_id == NULL || visual_id[0] == '\0')
        visual_id = "visual";
    // A visual attached several times with one controller mode (for instance DATA and VIEW, or
    // two DATA viewports) draws each attachment with its own MVP and viewport: later slots get
    // their own uniforms, otherwise the last write of the emission would serve every draw. The
    // first attachment keeps the historical key.
    uint32_t repeat = 0;
    for (uint32_t j = 0; j < visual_index; j++)
    {
        const char* other = render->u.render.visuals[j];
        if (other != NULL && strcmp(other, visual_id) == 0 &&
            render->u.render.controller_modes[j] == mode)
            repeat++;
    }
    char tag[256];
    // Every owned allocation of one panel shares its composition origin, so the panel id and the
    // local flag identify one attachment grid; values are rewritten every emission.
    if (repeat == 0)
        dvz_snprintf(
            tag, sizeof(tag), "%s_provider_%u_%s_local_%u", mode_tag, (uint32_t)provider,
            visual_id, (uint32_t)raster_target.panel_local);
    else
        dvz_snprintf(
            tag, sizeof(tag), "%s_provider_%u_%s_local_%u_repeat_%u", mode_tag,
            (uint32_t)provider, visual_id, (uint32_t)raster_target.panel_local, repeat);
    uint32_t flags =
        mode == DVZ_CONTROLLER_APPLY_ISOTROPIC_LOCAL ? DVZ_MVP_FLAGS_ISOTROPIC_LOCAL : 0;
    bool fixed = mode == DVZ_CONTROLLER_FIXED;
    const DvzMVP* override_mvp =
        render->u.render.visual_has_mvp[visual_index] ? &render->u.render.visual_mvp[visual_index]
                                                      : NULL;
    DvzPanelDesc raster =
        _render_viewport_rect(render, viewport_rect, cfg, raster_target);
    DvzSceneViewportUniform viewport = {raster.x, raster.y, raster.width, raster.height};
    const DvzFramePlanVisualMeta* meta = &render->u.render.visual_metadata[visual_index];
    DvzScenePolarViewportUniform polar = {0};
    const bool polar_clip = meta->has_metadata && meta->polar_clip;
    if (polar_clip)
        _polar_viewport_uniform(meta, cfg, raster_target, &polar);
    return _resolve_common_set(
        emitter, stream, render, common_bgl_id, tag, viewport_rect, fixed, flags, override_mvp,
        &viewport, polar_clip ? &polar : NULL, out_bg_id);
}


/**
 * Resolve the common bind group used by a single-draw GLSL render path.
 *
 * @param emitter the persistent emitter
 * @param stream the DRP2 command stream
 * @param render the render node
 * @param out_bgl_id the shared common bind group layout id
 * @param override_viewport optional attachment-space raster viewport
 * @param out_bg_id the resolved common bind group id
 * @return whether the common binding was resolved
 */
bool _scene_common_bindings_resolve_single_set(
    DvzFramePlanEmitter* emitter, DvzDrp2CommandStream* stream, const DvzFramePlanNode* render,
    uint64_t* out_bgl_id, uint64_t* out_bg_id)
{
    ANN(emitter);
    ANN(stream);
    ANN(render);
    ANN(out_bgl_id);
    ANN(out_bg_id);

    *out_bgl_id = 0;
    *out_bg_id = 0;

    bool ok = true;
    bool common_bgl_new = false;
    uint64_t common_bgl_id = _obj_id(emitter, "_bgl_scene_common", &common_bgl_new);
    if (common_bgl_id == 0)
        return false;
    if (common_bgl_new)
        ok = ok && _create_common_bind_group_layout(stream, common_bgl_id);

    DvzControllerMode mode =
        render->u.render.visual_count > 0 ? render->u.render.controller_modes[0] :
                                            DVZ_CONTROLLER_APPLY;
    const char* mode_tag = mode == DVZ_CONTROLLER_FIXED                 ? "fixed" :
                           mode == DVZ_CONTROLLER_APPLY_ISOTROPIC_LOCAL ? "apply_iso" :
                           mode == DVZ_CONTROLLER_APPLY_VIEW_PROJ       ? "view_proj" :
                                                                           "apply";
    bool fixed = mode == DVZ_CONTROLLER_FIXED;
    uint32_t mvp_flags =
        mode == DVZ_CONTROLLER_APPLY_ISOTROPIC_LOCAL ? DVZ_MVP_FLAGS_ISOTROPIC_LOCAL : 0;
    const DvzMVP* override_mvp =
        render->u.render.visual_count > 0 && render->u.render.visual_has_mvp[0]
            ? &render->u.render.visual_mvp[0]
            : NULL;
    DvzFramePlanViewportRect viewport_rect =
        render->u.render.visual_count > 0 && render->u.render.visual_metadata[0].has_metadata
            ? render->u.render.visual_metadata[0].viewport_rect
            : DVZ_FRAME_PLAN_VIEWPORT_PANEL;
    const char* visual_id = render->u.render.visual_count > 0 ? render->u.render.visuals[0] : "";
    if (visual_id == NULL || visual_id[0] == '\0')
        visual_id = "single";
    char tag[256];
    dvz_snprintf(tag, sizeof(tag), "%s_single_%s", mode_tag, visual_id);
    uint64_t common_bg_id = 0;
    ok = ok && _resolve_common_set(
                   emitter, stream, render, common_bgl_id, tag, viewport_rect, fixed, mvp_flags,
                   override_mvp, NULL, NULL, &common_bg_id);

    if (!ok)
        return false;
    *out_bgl_id = common_bgl_id;
    *out_bg_id = common_bg_id;
    return true;
}
