/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene panel geometry                                                                         */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_controllers.h"
#include "_scene.h"
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "controller_internal.h"
#include "registry/registry.h"
#include "datoviz/math/_cglm.h"
#include "datoviz/scene.h"


/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define PANEL_COORD_EPS 1e-12


/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the panzoom payload bound to one panel dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @return the borrowed panzoom payload, or NULL
 */
static DvzPanzoom* _scene_panel_bound_panzoom(const DvzPanel* panel, DvzDim dim)
{
    ANN(panel);
    if (dim > DVZ_DIM_Y)
        return NULL;
    DvzController* controller = panel->controllers[dim];
    if (controller != NULL && controller->type == DVZ_CONTROLLER_TYPE_PANZOOM)
        return controller->panzoom;
    if (controller == NULL)
        return panel->panzoom;
    return NULL;
}



/**
 * Check for a drag or a departure from the home transform on either bound dimension.
 *
 * @param panel panel whose controllers to inspect
 * @return whether the panel is navigating
 */
bool _scene_panel_panzoom_active(const DvzPanel* panel)
{
    for (uint32_t i = 0; i < 2; i++)
    {
        const DvzPanzoom* pz = _scene_panel_bound_panzoom(panel, (DvzDim)i);
        if (pz != NULL && (pz->interacting || pz->pan[i] != 0 || pz->zoom[i] != 1))
            return true;
    }
    return false;
}



/**
 * Compose a panel panzoom payload from its per-dimension bindings.
 *
 * @param panel the panel
 * @param out output panzoom payload
 * @return whether any panzoom state was found
 */
static bool _scene_panel_compose_panzoom(const DvzPanel* panel, DvzPanzoom* out)
{
    ANN(panel);
    ANN(out);
    DvzPanzoom* px = _scene_panel_bound_panzoom(panel, DVZ_DIM_X);
    DvzPanzoom* py = _scene_panel_bound_panzoom(panel, DVZ_DIM_Y);
    if (px == NULL && py == NULL)
        return false;

    dvz_memset(out, sizeof(DvzPanzoom), 0, sizeof(DvzPanzoom));
    out->zoom[0] = out->zoom[1] = 1.0f;
    out->zoom_center[0] = out->zoom_center[1] = 1.0f;
    out->zoom_min[0] = out->zoom_min[1] = 1e-3f;
    out->zoom_max[0] = out->zoom_max[1] = 1e+4f;
    out->has_zoom_limits = true;
    out->viewport_size[0] = 800.0f;
    out->viewport_size[1] = 600.0f;

    if (px != NULL)
    {
        out->pan[0] = px->pan[0];
        out->pan_center[0] = px->pan_center[0];
        out->zoom[0] = px->zoom[0];
        out->zoom_center[0] = px->zoom_center[0];
        out->zoom_min[0] = px->zoom_min[0];
        out->zoom_max[0] = px->zoom_max[0];
        out->pan_locked[0] = px->pan_locked[0];
        out->zoom_locked[0] = px->zoom_locked[0];
        out->flags |= px->flags & ~DVZ_PANZOOM_FLAGS_FIXED_Y;
        out->has_zoom_limits = out->has_zoom_limits || px->has_zoom_limits;
    }
    if (py != NULL)
    {
        out->pan[1] = py->pan[1];
        out->pan_center[1] = py->pan_center[1];
        out->zoom[1] = py->zoom[1];
        out->zoom_center[1] = py->zoom_center[1];
        out->zoom_min[1] = py->zoom_min[1];
        out->zoom_max[1] = py->zoom_max[1];
        out->pan_locked[1] = py->pan_locked[1];
        out->zoom_locked[1] = py->zoom_locked[1];
        out->flags |= py->flags & ~DVZ_PANZOOM_FLAGS_FIXED_X;
        out->has_zoom_limits = out->has_zoom_limits || py->has_zoom_limits;
    }
    return true;
}



/**
 * Return the user-controlled scale for one panel.
 *
 * @param panel the panel
 * @return positive finite user scale
 */
static float _scene_panel_user_scale(const DvzPanel* panel)
{
    ANN(panel);
    return _scene_scale_or_one(panel->figure != NULL ? panel->figure->user_scale : 1.0f);
}



/**
 * Scale one logical-pixel reserve by the panel user scale.
 *
 * @param panel the panel
 * @param reserve input reserve
 * @return scaled reserve
 */
DvzPanelReserve _scene_panel_scaled_reserve(const DvzPanel* panel, const DvzPanelReserve* reserve)
{
    ANN(panel);
    ANN(reserve);
    const float scale = _scene_panel_user_scale(panel);
    return (DvzPanelReserve){
        .left_px = reserve->left_px * scale,
        .right_px = reserve->right_px * scale,
        .top_px = reserve->top_px * scale,
        .bottom_px = reserve->bottom_px * scale,
    };
}



/**
 * Resolve the effective plot reserve for geometry.
 *
 * Manual pixel reserves and adornment reserves are UI-like logical-pixel quantities and follow
 * user_scale.
 *
 * @param panel panel owning reserve contributions
 * @return effective geometry reserve
 */
static DvzPanelReserve _scene_panel_effective_reserve(const DvzPanel* panel)
{
    ANN(panel);
    DvzPanelReserve effective = _scene_panel_scaled_reserve(panel, &panel->reserve);
    if (!_panel_reserve_valid(panel, &effective))
        effective = (DvzPanelReserve){0};
    _scene_panel_apply_plot_aspect(panel, &effective);
    return effective;
}



/**
 * Shrink the plot box to a panel's fixed plot aspect by growing the reserve.
 *
 * The plot box becomes the largest rectangle with the requested width/height ratio inside the
 * space left by padding and reserve, placed by the panel's anchor fractions.
 *
 * @param panel the panel
 * @param reserve effective geometry reserve, grown in place
 * @return whether the aspect changed the reserve
 */
bool _scene_panel_apply_plot_aspect(const DvzPanel* panel, DvzPanelReserve* reserve)
{
    ANN(panel);
    ANN(reserve);
    float aspect = panel->plot_aspect;
    float anchor[2] = {panel->plot_anchor[0], panel->plot_anchor[1]};
    // A polar panel without an explicit plot aspect keeps the box of its projected sector,
    // centered (Matplotlib `adjustable='box'`, anchor 'C').
    if ((!(aspect > 0.0f) || !isfinite(aspect)) && _panel_polar_box_aspect(panel, &aspect))
        anchor[0] = anchor[1] = 0.5f;
    if (!(aspect > 0.0f) || !isfinite(aspect))
        return false;
    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_size(panel, &width, &height);
    DvzPanelReserve padding = panel->padding;
    if (_panel_padding_valid(panel, &padding))
        padding = _scene_panel_scaled_reserve(panel, &padding);
    if (!_panel_padding_valid(panel, &padding))
        padding = (DvzPanelReserve){0};
    const float plot_w =
        width - padding.left_px - padding.right_px - reserve->left_px - reserve->right_px;
    const float plot_h =
        height - padding.top_px - padding.bottom_px - reserve->top_px - reserve->bottom_px;
    if (!(plot_w > 0.0f) || !(plot_h > 0.0f))
        return false;
    // Ignore sub-pixel differences so an exact fit does not report a shrink.
    if (plot_w > aspect * plot_h + 0.01f)
    {
        const float slack = plot_w - aspect * plot_h;
        reserve->left_px += anchor[0] * slack;
        reserve->right_px += (1.0f - anchor[0]) * slack;
        return true;
    }
    if (plot_h > plot_w / aspect + 0.01f)
    {
        const float slack = plot_h - plot_w / aspect;
        reserve->top_px += anchor[1] * slack;
        reserve->bottom_px += (1.0f - anchor[1]) * slack;
        return true;
    }
    return false;
}



/**
 * Return whether a panel's fixed plot aspect currently shrinks its plot box.
 *
 * @param panel the panel
 * @return whether the plot box is smaller than the space left by reserves
 */
bool _scene_panel_aspect_shrinks(const DvzPanel* panel)
{
    ANN(panel);
    DvzPanelReserve effective = _scene_panel_scaled_reserve(panel, &panel->reserve);
    if (!_panel_reserve_valid(panel, &effective))
        effective = (DvzPanelReserve){0};
    return _scene_panel_apply_plot_aspect(panel, &effective);
}


/**
 * Initialize an identity MVP.
 *
 * @param out output MVP
 */
static void _scene_panel_identity_mvp(DvzMVP* out)
{
    ANN(out);
    glm_mat4_identity(out->model);
    glm_mat4_identity(out->view);
    glm_mat4_identity(out->proj);
    out->time = 0.0f;
    out->flags = 0;
}


/**
 * Return the panel's visible panzoom extent from per-dimension bindings.
 *
 * @param panel the panel
 * @param out extent as xmin, xmax, ymin, ymax
 * @return whether a finite extent was written
 */
bool _scene_panel_panzoom_extent(const DvzPanel* panel, float out[4])
{
    ANN(panel);
    ANN(out);
    DvzPanelView2DResolved view = {0};
    if (!_scene_panel_view2d_resolve(panel, &view))
        return false;

    DvzPanzoom panzoom = {0};
    if (!_scene_panel_compose_panzoom(panel, &panzoom))
    {
        panzoom.zoom[0] = 1.0f;
        panzoom.zoom[1] = 1.0f;
    }
    DvzRect plot = {0};
    (void)dvz_panel_plot_rect_px(panel, &plot);
    DvzPanzoomResolved resolved = {0};
    if (!dvz_panzoom_resolve(
            &panzoom,
            &(DvzPanzoomEval){
                .base_extent =
                    {view.view_extent[0], view.view_extent[1], view.view_extent[2],
                     view.view_extent[3]},
                .viewport_width = plot.width,
                .viewport_height = plot.height,
            },
            &resolved))
    {
        return false;
    }
    out[0] = resolved.visible_extent[0];
    out[1] = resolved.visible_extent[1];
    out[2] = resolved.visible_extent[2];
    out[3] = resolved.visible_extent[3];
    return true;
}



/**
 * Return the navigation zoom factors of a panel, 1 without panzoom.
 *
 * The visible extent rounds its bounds to float32 around the panned center, so its width moves by
 * an ulp under a pure pan; the factors come from the panzoom state instead, as the navigation
 * projection does.
 *
 * @param panel the panel
 * @param out the zoom factors along x and y
 */
void _scene_panel_panzoom_zoom(const DvzPanel* panel, double out[2])
{
    ANN(panel);
    ANN(out);
    out[0] = out[1] = 1.0;
    DvzPanzoom panzoom = {0};
    if (_scene_panel_compose_panzoom(panel, &panzoom) && isfinite(panzoom.zoom[0]) &&
        isfinite(panzoom.zoom[1]) && panzoom.zoom[0] > 0.0f && panzoom.zoom[1] > 0.0f)
    {
        out[0] = (double)panzoom.zoom[0];
        out[1] = (double)panzoom.zoom[1];
    }
}



/**
 * Size a panel's camera viewport from its plot rectangle.
 *
 * DATA visuals draw in the plot viewport, so the camera aspect must follow the plot rectangle,
 * not the whole panel: a title, colorbar or legend reserve would otherwise stretch 3D content.
 * Without reserves or padding the plot rectangle is the panel and nothing changes.
 *
 * @param panel the panel; its camera, if any, is updated
 */
void _scene_panel_sync_camera_viewport(const DvzPanel* panel)
{
    ANN(panel);
    if (panel->camera == NULL)
        return;
    DvzRect plot = {0};
    (void)dvz_panel_plot_rect_px(panel, &plot);
    if (!(plot.width > 0.0f) || !(plot.height > 0.0f))
        _scene_panel_pixel_size(panel, &plot.width, &plot.height);
    dvz_camera_resize(panel->camera, plot.width, plot.height);
}



/**
 * Build the per-panel apply MVP from the active controller state.
 *
 * @param panel the panel
 * @param out the destination MVP
 */
void _scene_panel_apply_mvp(const DvzPanel* panel, DvzMVP* out)
{
    ANN(panel);
    ANN(out);
    _scene_panel_identity_mvp(out);
    if (panel->camera != NULL)
    {
        _scene_panel_sync_camera_viewport(panel);
        dvz_camera_mvp(panel->camera, out);
    }
    else
    {
        DvzPanzoom panzoom = {0};
        bool has_panzoom = _scene_panel_compose_panzoom(panel, &panzoom);
        if (!has_panzoom && panel->view2d_enabled)
        {
            panzoom.zoom[0] = 1.0f;
            panzoom.zoom[1] = 1.0f;
            has_panzoom = true;
        }
        DvzPanelView2DResolved view = {0};
        DvzRect plot = {0};
        (void)dvz_panel_plot_rect_px(panel, &plot);
        DvzPanzoomResolved resolved = {0};
        if (has_panzoom && _scene_panel_view2d_resolve(panel, &view) &&
            dvz_panzoom_resolve(
                &panzoom,
                &(DvzPanzoomEval){
                    .base_extent =
                        {view.view_extent[0], view.view_extent[1], view.view_extent[2],
                         view.view_extent[3]},
                    .viewport_width = plot.width,
                    .viewport_height = plot.height,
                },
                &resolved))
        {
            *out = resolved.mvp;
        }
    }
    if (panel->arcball != NULL)
    {
        if (panel->camera != NULL)
            _dvz_arcball_camera(panel->arcball, out->view, out->proj);
        else
            _dvz_arcball_clear_view(panel->arcball);
        dvz_arcball_mvp(panel->arcball, out);
    }
}


/**
 * Build the old normalized-panel panzoom MVP for PANEL-coordinate attachments.
 *
 * @param panel the panel
 * @param out the destination MVP
 */
static void _scene_panel_apply_panel_mvp(const DvzPanel* panel, DvzMVP* out)
{
    ANN(panel);
    ANN(out);
    _scene_panel_identity_mvp(out);
    if (panel->camera != NULL)
    {
        _scene_panel_sync_camera_viewport(panel);
        dvz_camera_mvp(panel->camera, out);
        return;
    }

    DvzPanzoom panzoom = {0};
    if (_scene_panel_compose_panzoom(panel, &panzoom))
        dvz_panzoom_mvp(&panzoom, out);
}



/**
 * Build the transform from panel-local logical pixels to normalized panel coordinates.
 *
 * @param panel panel defining the logical pixel rectangle
 * @param out destination model transform
 * @return whether the panel has a non-empty pixel rectangle
 */
static bool _scene_panel_pixel_model(const DvzPanel* panel, mat4 out)
{
    ANN(panel);
    ANN(out);
    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_size(panel, &width, &height);
    if (!(width > 0.0f) || !(height > 0.0f))
        return false;

    glm_mat4_identity(out);
    out[0][0] = 2.0f / width;
    out[1][1] = -2.0f / height;
    out[3][0] = -1.0f;
    out[3][1] = +1.0f;
    return true;
}


/**
 * Compose the effective MVP for one visual attachment.
 *
 * @param panel the panel owning the attachment
 * @param visual the visual
 * @param attach the panel attachment
 * @param apply_mvp optional precomputed panel APPLY MVP
 * @param out destination MVP
 * @return whether the MVP was resolved
 */
bool _scene_panel_attachment_mvp(
    const DvzPanel* panel, const DvzVisual* visual, const DvzPanelAttach* attach,
    const DvzMVP* apply_mvp, DvzMVP* out)
{
    ANN(panel);
    ANN(visual);
    ANN(attach);
    ANN(out);

    if (attach->coord_space == DVZ_VISUAL_COORD_PANEL)
        _scene_panel_apply_panel_mvp(panel, out);
    else if (apply_mvp != NULL)
        *out = *apply_mvp;
    else
        _scene_panel_apply_mvp(panel, out);

    if (attach->controller_mode == DVZ_CONTROLLER_FIXED)
    {
        glm_mat4_identity(out->model);
        glm_mat4_identity(out->view);
        glm_mat4_identity(out->proj);
        out->flags = 0;
    }
    else if (attach->controller_mode == DVZ_CONTROLLER_APPLY_VIEW_PROJ)
    {
        glm_mat4_identity(out->model);
    }

    if (attach->coord_space == DVZ_VISUAL_COORD_PANEL_PIXEL)
    {
        mat4 pixel = GLM_MAT4_IDENTITY_INIT;
        mat4 composed = GLM_MAT4_IDENTITY_INIT;
        if (!_scene_panel_pixel_model(panel, pixel))
            return false;
        glm_mat4_mul(out->model, pixel, composed);
        glm_mat4_copy(composed, out->model);
    }

    if (attach->coord_space == DVZ_VISUAL_COORD_DATA)
    {
        mat4 data = GLM_MAT4_IDENTITY_INIT;
        mat4 composed = GLM_MAT4_IDENTITY_INIT;
        if (!_scene_panel_data_model_at(panel, attach->domain_x, attach->domain_y, data))
            return false;
        if (visual->ops && visual->ops->data_origin)
        {
            const double* origin = visual->ops->data_origin(visual);
            DvzPanelView2DResolved resolved = {0};
            if (!origin || !_scene_panel_view2d_resolve(panel, &resolved) || resolved.projected)
                return false;
            const double* endpoints[] = {resolved.scaled_x, resolved.scaled_y};
            for (uint32_t k = 0; k < 2; k++)
            {
                double scale = ((double)resolved.view_extent[2*k+1] -
                    resolved.view_extent[2*k]) / (endpoints[k][1] - endpoints[k][0]);
                double translation = resolved.view_extent[2*k] +
                    (origin[k] - endpoints[k][0]) * scale;
                if (!isfinite(scale) || !isfinite(translation) ||
                    fabs(scale)>FLT_MAX || fabs(translation)>FLT_MAX)
                    return false;
                data[k][k] = (float)scale;
                data[3][k] = (float)translation;
            }
        }
        if (attach->fraction_axis != DVZ_PLOT_FRACTION_AXIS_NONE)
        {
            float extent[4] = {0};
            if (!_scene_panel_panzoom_extent(panel, extent))
                return false;
            uint32_t k = attach->fraction_axis == DVZ_PLOT_FRACTION_AXIS_X ? 0u : 1u;
            float lo = extent[2 * k], span = extent[2 * k + 1] - lo;
            if (!isfinite(lo) || !isfinite(span) || fabsf(span) <= PANEL_COORD_EPS)
                return false;
            for (uint32_t j = 0; j < 4; j++)
                data[j][k] = 0.0f;
            data[k][k] = span;
            data[3][k] = lo;
        }
        glm_mat4_mul(out->model, data, composed);
        glm_mat4_copy(composed, out->model);
    }

    // A nonlinear-axis attachment draws scaled geometry in which the local transform is baked
    // before the axis scales: applying it again here would be wrong.
    if (visual->has_local_transform && !_attach_scaled(panel, attach))
    {
        mat4 local = GLM_MAT4_IDENTITY_INIT;
        mat4 composed = GLM_MAT4_IDENTITY_INIT;
        for (uint32_t col = 0; col < 4; col++)
        {
            for (uint32_t row = 0; row < 4; row++)
                local[col][row] = visual->local_transform[col][row];
        }
        glm_mat4_mul(out->model, local, composed);
        glm_mat4_copy(composed, out->model);
    }
    return true;
}



/**
 * Return a panel's pixel size.
 *
 * @param panel the panel
 * @param out_width output width in pixels
 * @param out_height output height in pixels
 */
void _scene_panel_pixel_size(const DvzPanel* panel, float* out_width, float* out_height)
{
    ANN(panel);
    ANN(out_width);
    ANN(out_height);
    float figure_width = panel->figure != NULL ? (float)panel->figure->width : 800.0f;
    float figure_height = panel->figure != NULL ? (float)panel->figure->height : 600.0f;
    float width = panel->desc.width * figure_width;
    float height = panel->desc.height * figure_height;
    *out_width = width > 0.0f ? width : 0.0f;
    *out_height = height > 0.0f ? height : 0.0f;
}



/**
 * Return a panel's pixel rectangle.
 *
 * @param panel the panel
 * @param out_x output x origin in pixels
 * @param out_y output y origin in pixels
 * @param out_width output width in pixels
 * @param out_height output height in pixels
 */
void _scene_panel_pixel_rect(
    const DvzPanel* panel, float* out_x, float* out_y, float* out_width, float* out_height)
{
    ANN(panel);
    ANN(out_x);
    ANN(out_y);
    ANN(out_width);
    ANN(out_height);
    float figure_width = panel->figure != NULL ? (float)panel->figure->width : 800.0f;
    float figure_height = panel->figure != NULL ? (float)panel->figure->height : 600.0f;
    *out_x = panel->desc.x * figure_width;
    *out_y = panel->desc.y * figure_height;
    _scene_panel_pixel_size(panel, out_width, out_height);
}


/**
 * Return a panel's padded inner pixel size.
 *
 * @param panel the panel
 * @param out_width output width in pixels
 * @param out_height output height in pixels
 */
static void
_scene_panel_inner_pixel_size(const DvzPanel* panel, float* out_width, float* out_height)
{
    ANN(panel);
    ANN(out_width);
    ANN(out_height);
    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_size(panel, &width, &height);
    DvzPanelReserve padding = panel->padding;
    if (_panel_padding_valid(panel, &padding))
        padding = _scene_panel_scaled_reserve(panel, &padding);
    if (!_panel_padding_valid(panel, &padding))
        padding = (DvzPanelReserve){0};

    *out_width = width - padding.left_px - padding.right_px;
    *out_height = height - padding.top_px - padding.bottom_px;
}



/**
 * Return a panel's padded inner pixel rectangle.
 *
 * @param panel the panel
 * @param out_x output x origin in pixels
 * @param out_y output y origin in pixels
 * @param out_width output width in pixels
 * @param out_height output height in pixels
 */
void _scene_panel_inner_pixel_rect(
    const DvzPanel* panel, float* out_x, float* out_y, float* out_width, float* out_height)
{
    ANN(panel);
    ANN(out_x);
    ANN(out_y);
    ANN(out_width);
    ANN(out_height);

    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float panel_width = 0.0f;
    float panel_height = 0.0f;
    _scene_panel_pixel_rect(panel, &panel_x, &panel_y, &panel_width, &panel_height);
    DvzPanelReserve padding = panel->padding;
    if (_panel_padding_valid(panel, &padding))
        padding = _scene_panel_scaled_reserve(panel, &padding);
    if (!_panel_padding_valid(panel, &padding))
        padding = (DvzPanelReserve){0};

    *out_x = panel_x + padding.left_px;
    *out_y = panel_y + padding.top_px;
    *out_width = panel_width - padding.left_px - padding.right_px;
    *out_height = panel_height - padding.top_px - padding.bottom_px;
}



/**
 * Return a panel's plot rectangle in panel visual coordinates.
 *
 * @param panel the panel
 * @param out output rectangle as xmin, xmax, ymin, ymax
 */
void _scene_panel_plot_visual_rect(const DvzPanel* panel, float out[4])
{
    ANN(panel);
    ANN(out);
    DvzPanelReserve padding = panel->padding;
    if (_panel_padding_valid(panel, &padding))
        padding = _scene_panel_scaled_reserve(panel, &padding);
    if (!_panel_padding_valid(panel, &padding))
        padding = (DvzPanelReserve){0};
    DvzPanelReserve reserve = _scene_panel_effective_reserve(panel);

    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_size(panel, &width, &height);
    const float left = width > 0.0f ? (padding.left_px + reserve.left_px) / width : 0.0f;
    const float right = width > 0.0f ? (padding.right_px + reserve.right_px) / width : 0.0f;
    const float top = height > 0.0f ? (padding.top_px + reserve.top_px) / height : 0.0f;
    const float bottom = height > 0.0f ? (padding.bottom_px + reserve.bottom_px) / height : 0.0f;

    out[0] = -1.0f + 2.0f * left;
    out[1] = +1.0f - 2.0f * right;
    out[2] = -1.0f + 2.0f * bottom;
    out[3] = +1.0f - 2.0f * top;

    if (out[1] <= out[0] || out[3] <= out[2])
    {
        out[0] = -1.0f;
        out[1] = +1.0f;
        out[2] = -1.0f;
        out[3] = +1.0f;
    }
}



/**
 * Return a panel's plot rectangle in figure pixels.
 *
 * @param panel the panel
 * @param out_x output x origin in pixels
 * @param out_y output y origin in pixels
 * @param out_width output width in pixels
 * @param out_height output height in pixels
 */
void _scene_panel_plot_pixel_rect(
    const DvzPanel* panel, float* out_x, float* out_y, float* out_width, float* out_height)
{
    ANN(panel);
    ANN(out_x);
    ANN(out_y);
    ANN(out_width);
    ANN(out_height);

    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float panel_width = 0.0f;
    float panel_height = 0.0f;
    _scene_panel_inner_pixel_rect(panel, &panel_x, &panel_y, &panel_width, &panel_height);

    DvzPanelReserve reserve = _scene_panel_effective_reserve(panel);

    *out_x = panel_x + reserve.left_px;
    *out_y = panel_y + reserve.top_px;
    *out_width = panel_width - reserve.left_px - reserve.right_px;
    *out_height = panel_height - reserve.top_px - reserve.bottom_px;
}



/**
 * Return a panel's plot rectangle in normalized figure coordinates.
 *
 * @param panel the panel
 * @return normalized plot rectangle
 */
DvzPanelDesc _scene_panel_plot_desc(const DvzPanel* panel)
{
    ANN(panel);

    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float panel_width = 0.0f;
    float panel_height = 0.0f;
    _scene_panel_inner_pixel_rect(panel, &panel_x, &panel_y, &panel_width, &panel_height);
    DvzPanelReserve reserve = _scene_panel_effective_reserve(panel);

    const float left = panel_width > 0.0f ? reserve.left_px / panel_width : 0.0f;
    const float right = panel_width > 0.0f ? reserve.right_px / panel_width : 0.0f;
    const float top = panel_height > 0.0f ? reserve.top_px / panel_height : 0.0f;
    const float bottom = panel_height > 0.0f ? reserve.bottom_px / panel_height : 0.0f;

    return (DvzPanelDesc){
        .x = panel->figure != NULL && panel->figure->width > 0
                 ? (panel_x + reserve.left_px) / (float)panel->figure->width
                 : panel->desc.x + left * panel->desc.width,
        .y = panel->figure != NULL && panel->figure->height > 0
                 ? (panel_y + reserve.top_px) / (float)panel->figure->height
                 : panel->desc.y + top * panel->desc.height,
        .width =
            panel->figure != NULL && panel->figure->width > 0
                ? (panel_width - reserve.left_px - reserve.right_px) / (float)panel->figure->width
                : (1.0f - left - right) * panel->desc.width,
        .height = panel->figure != NULL && panel->figure->height > 0
                      ? (panel_height - reserve.top_px - reserve.bottom_px) /
                            (float)panel->figure->height
                      : (1.0f - top - bottom) * panel->desc.height,
    };
}



/*************************************************************************************************/
/*  Panel coordinate transforms                                                                  */
/*************************************************************************************************/

static bool _panel_coord_space_valid(DvzPanelCoordSpace space)
{
    switch (space)
    {
    case DVZ_PANEL_COORD_FIGURE_PX:
    case DVZ_PANEL_COORD_PANEL_PX:
    case DVZ_PANEL_COORD_INNER_PX:
    case DVZ_PANEL_COORD_PLOT_PX:
    case DVZ_PANEL_COORD_DATA:
    case DVZ_PANEL_COORD_VIEW:
        return true;
    default:
        return false;
    }
}


static bool _panel_coord_is_pixel_space(DvzPanelCoordSpace space)
{
    return space == DVZ_PANEL_COORD_FIGURE_PX || space == DVZ_PANEL_COORD_PANEL_PX ||
           space == DVZ_PANEL_COORD_INNER_PX || space == DVZ_PANEL_COORD_PLOT_PX;
}


static int _panel_coord_pixel_rank(DvzPanelCoordSpace space)
{
    switch (space)
    {
    case DVZ_PANEL_COORD_FIGURE_PX:
        return 0;
    case DVZ_PANEL_COORD_PANEL_PX:
        return 1;
    case DVZ_PANEL_COORD_INNER_PX:
        return 2;
    case DVZ_PANEL_COORD_PLOT_PX:
        return 3;
    default:
        return -1;
    }
}


static bool _panel_coord_finite2(const double p[2])
{
    return p != NULL && isfinite(p[0]) && isfinite(p[1]);
}


static bool _panel_coord_rect_valid(const DvzRect* rect)
{
    return rect != NULL && isfinite(rect->x) && isfinite(rect->y) && isfinite(rect->width) &&
           isfinite(rect->height) && rect->width > 0.0f && rect->height > 0.0f;
}


static bool _panel_coord_outer_rect(const DvzPanel* panel, DvzRect* out)
{
    if (panel == NULL || out == NULL)
        return false;
    _scene_panel_pixel_rect(panel, &out->x, &out->y, &out->width, &out->height);
    return _panel_coord_rect_valid(out);
}


static bool
_panel_coord_rect_for_space(const DvzPanel* panel, DvzPanelCoordSpace space, DvzRect* out)
{
    if (panel == NULL || out == NULL)
        return false;
    switch (space)
    {
    case DVZ_PANEL_COORD_PANEL_PX:
        return _panel_coord_outer_rect(panel, out);
    case DVZ_PANEL_COORD_INNER_PX:
        return dvz_panel_inner_rect_px(panel, out) && _panel_coord_rect_valid(out);
    case DVZ_PANEL_COORD_PLOT_PX:
        return dvz_panel_plot_rect_px(panel, out) && _panel_coord_rect_valid(out);
    default:
        return false;
    }
}


static bool _panel_coord_figure_in_rect(const DvzRect* rect, const double figure[2])
{
    ANN(rect);
    ANN(figure);
    return figure[0] >= (double)rect->x && figure[0] <= (double)rect->x + (double)rect->width &&
           figure[1] >= (double)rect->y && figure[1] <= (double)rect->y + (double)rect->height;
}


static bool _panel_coord_local_in_rect(const DvzRect* rect, const double local[2])
{
    ANN(rect);
    ANN(local);
    return local[0] >= 0.0 && local[0] <= (double)rect->width && local[1] >= 0.0 &&
           local[1] <= (double)rect->height;
}


static bool _panel_coord_view_extent(const DvzPanel* panel, float out[4])
{
    if (panel == NULL || out == NULL)
        return false;
    if (!_scene_panel_panzoom_extent(panel, out))
        return false;
    return isfinite(out[0]) && isfinite(out[1]) && isfinite(out[2]) && isfinite(out[3]) &&
           fabs((double)out[1] - (double)out[0]) > PANEL_COORD_EPS &&
           fabs((double)out[3] - (double)out[2]) > PANEL_COORD_EPS;
}


/**
 * Map one DATA point of a projected panel to VIEW through a coordinate chain: scales and
 * projection in float64, then the stored float32 affine fit evaluated in float64.
 */
static bool _panel_coord_projected_data_to_view(
    const DvzPanelView2DResolved* resolved, const DvzCoordChain* chain, const double data[2],
    double view[2])
{
    double uv[2] = {0};
    _coord_chain_forward(chain, data, uv);
    const mat4* m = &resolved->data_to_view;
    view[0] = (double)(*m)[0][0] * uv[0] + (double)(*m)[1][0] * uv[1] + (double)(*m)[3][0];
    view[1] = (double)(*m)[0][1] * uv[0] + (double)(*m)[1][1] * uv[1] + (double)(*m)[3][1];
    return _panel_coord_finite2(view);
}


/**
 * Invert one VIEW point of a projected panel to DATA through a coordinate chain: the float32
 * affine fit inverted in float64, the projection inverse (angle in [theta_min, theta_min + 2 pi),
 * theta_min at the pole), then the inverse scales.
 */
static bool _panel_coord_projected_view_to_data(
    const DvzPanelView2DResolved* resolved, const DvzCoordChain* chain, const double view[2],
    double data[2])
{
    const mat4* m = &resolved->data_to_view;
    const double a = (double)(*m)[0][0], b = (double)(*m)[1][0];
    const double c = (double)(*m)[0][1], d = (double)(*m)[1][1];
    const double det = a * d - b * c;
    if (!isfinite(det) || fabs(det) <= PANEL_COORD_EPS * PANEL_COORD_EPS)
        return false;
    const double x = view[0] - (double)(*m)[3][0];
    const double y = view[1] - (double)(*m)[3][1];
    const double uv[2] = {(d * x - b * y) / det, (a * y - c * x) / det};
    double scaled[2] = {0};
    _coord_projection_inverse(
        &chain->projection, resolved->theta_min, DVZ_COORD_POLAR_POLE_REL * resolved->rho_max, uv,
        scaled);
    data[0] = _axis_scale_inverse(&chain->scales[0], scaled[0]);
    data[1] = _axis_scale_inverse(&chain->scales[1], scaled[1]);
    return _panel_coord_finite2(data);
}


/**
 * Return the coordinate chain of a panel's primary domains.
 */
static bool _panel_coord_primary_chain(const DvzPanel* panel, DvzCoordChain* out)
{
    const DvzAxisScaleDesc linear = dvz_axis_scale_desc();
    const DvzAxisScaleDesc* sx = _panel_axis_scale(panel, DVZ_DIM_X);
    const DvzAxisScaleDesc* sy = _panel_axis_scale(panel, DVZ_DIM_Y);
    out->scales[0] = sx != NULL ? *sx : linear;
    out->scales[1] = sy != NULL ? *sy : linear;
    return _panel_projection_resolve(panel, &out->projection);
}


static bool _panel_coord_data_to_view(const DvzPanel* panel, const double data[2], double view[2])
{
    if (panel == NULL || !_panel_coord_finite2(data) || view == NULL)
        return false;
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_view2d_resolve(panel, &resolved))
        return false;
    if (resolved.projected)
    {
        DvzCoordChain chain = {0};
        return _panel_coord_primary_chain(panel, &chain) &&
               _panel_coord_projected_data_to_view(&resolved, &chain, data, view);
    }
    const double sx = (double)resolved.data_to_view[0][0];
    const double sy = (double)resolved.data_to_view[1][1];
    const double tx = (double)resolved.data_to_view[3][0];
    const double ty = (double)resolved.data_to_view[3][1];
    view[0] = sx * _panel_scale_forward(panel, DVZ_DIM_X, data[0]) + tx;
    view[1] = sy * _panel_scale_forward(panel, DVZ_DIM_Y, data[1]) + ty;
    return _panel_coord_finite2(view);
}


static bool _panel_coord_view_to_data(const DvzPanel* panel, const double view[2], double data[2])
{
    if (panel == NULL || !_panel_coord_finite2(view) || data == NULL)
        return false;
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_view2d_resolve(panel, &resolved))
        return false;
    if (resolved.projected)
    {
        DvzCoordChain chain = {0};
        return _panel_coord_primary_chain(panel, &chain) &&
               _panel_coord_projected_view_to_data(&resolved, &chain, view, data);
    }
    const double sx = (double)resolved.data_to_view[0][0];
    const double sy = (double)resolved.data_to_view[1][1];
    const double tx = (double)resolved.data_to_view[3][0];
    const double ty = (double)resolved.data_to_view[3][1];
    if (!isfinite(sx) || !isfinite(sy) || fabs(sx) <= PANEL_COORD_EPS ||
        fabs(sy) <= PANEL_COORD_EPS)
    {
        return false;
    }
    data[0] = _panel_scale_inverse(panel, DVZ_DIM_X, (view[0] - tx) / sx);
    data[1] = _panel_scale_inverse(panel, DVZ_DIM_Y, (view[1] - ty) / sy);
    return _panel_coord_finite2(data);
}


static bool
_panel_coord_view_to_plot_px(const DvzPanel* panel, const double view[2], double plot_px[2])
{
    if (panel == NULL || !_panel_coord_finite2(view) || plot_px == NULL)
        return false;
    DvzRect plot = {0};
    float extent[4] = {0};
    if (!dvz_panel_plot_rect_px(panel, &plot) || !_panel_coord_rect_valid(&plot) ||
        !_panel_coord_view_extent(panel, extent))
    {
        return false;
    }
    const double sx = (double)extent[1] - (double)extent[0];
    const double sy = (double)extent[3] - (double)extent[2];
    plot_px[0] = (view[0] - (double)extent[0]) / sx * (double)plot.width;
    plot_px[1] = ((double)extent[3] - view[1]) / sy * (double)plot.height;
    return _panel_coord_finite2(plot_px);
}


static bool
_panel_coord_plot_px_to_view(const DvzPanel* panel, const double plot_px[2], double view[2])
{
    if (panel == NULL || !_panel_coord_finite2(plot_px) || view == NULL)
        return false;
    DvzRect plot = {0};
    float extent[4] = {0};
    if (!dvz_panel_plot_rect_px(panel, &plot) || !_panel_coord_rect_valid(&plot) ||
        !_panel_coord_view_extent(panel, extent))
    {
        return false;
    }
    const double sx = (double)extent[1] - (double)extent[0];
    const double sy = (double)extent[3] - (double)extent[2];
    view[0] = (double)extent[0] + plot_px[0] / (double)plot.width * sx;
    view[1] = (double)extent[3] - plot_px[1] / (double)plot.height * sy;
    return _panel_coord_finite2(view);
}


static bool
_panel_coord_data_to_plot_px(const DvzPanel* panel, const double data[2], double plot_px[2])
{
    double view[2] = {0};
    return _panel_coord_data_to_view(panel, data, view) &&
           _panel_coord_view_to_plot_px(panel, view, plot_px);
}


static bool
_panel_coord_plot_px_to_data(const DvzPanel* panel, const double plot_px[2], double data[2])
{
    double view[2] = {0};
    return _panel_coord_plot_px_to_view(panel, plot_px, view) &&
           _panel_coord_view_to_data(panel, view, data);
}



/*************************************************************************************************/
/*  Polar frame                                                                                  */
/*************************************************************************************************/

void _polar_frame_uv_to_px(const DvzPolarFrame* frame, const double uv[2], double px[2])
{
    ANN(frame);
    const double(*m)[3] = frame->uv_to_px;
    const double u = uv[0], v = uv[1];
    px[0] = m[0][0] * u + m[0][1] * v + m[0][2];
    px[1] = m[1][0] * u + m[1][1] * v + m[1][2];
}



void _polar_frame_px_to_uv(const DvzPolarFrame* frame, const double px[2], double uv[2])
{
    ANN(frame);
    const double(*m)[3] = frame->px_to_uv;
    const double x = px[0], y = px[1];
    uv[0] = m[0][0] * x + m[0][1] * y + m[0][2];
    uv[1] = m[1][0] * x + m[1][1] * y + m[1][2];
}



bool _polar_frame_contains_px(const DvzPolarFrame* frame, const double px[2])
{
    ANN(frame);
    double uv[2] = {0};
    _polar_frame_px_to_uv(frame, px, uv);
    const double rho = hypot(uv[0], uv[1]);
    if (!(rho >= frame->rho_in) || !(rho <= frame->rho_view))
        return false;
    if (frame->full)
        return true;
    const double two_pi = 6.283185307179586476925286766559;
    double d = fmod(atan2(uv[1], uv[0]) - frame->theta[0], two_pi);
    if (d < 0.0)
        d += two_pi;
    return d <= frame->theta[1] - frame->theta[0];
}



bool _panel_polar_frame(const DvzPanel* panel, DvzPolarFrame* out)
{
    ANN(out);
    memset(out, 0, sizeof(*out));
    if (panel == NULL || panel->coord_transform.kind != DVZ_COORD_TRANSFORM_POLAR)
        return false;
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_view2d_resolve(panel, &resolved) || !resolved.projected)
        return false;
    if (!_panel_coord_primary_chain(panel, &out->chain))
        return false;
    DvzRect plot = {0};
    float extent[4] = {0};
    if (!dvz_panel_plot_rect_px(panel, &plot) || !_panel_coord_rect_valid(&plot) ||
        !_panel_coord_view_extent(panel, extent))
        return false;
    out->plot = plot;

    // uv -> VIEW (the stored float32 affine fit, in float64) -> figure logical pixels.
    mat4* d = &resolved.data_to_view;
    const double ex = (double)extent[1] - (double)extent[0];
    const double ey = (double)extent[3] - (double)extent[2];
    const double kx = (double)plot.width / ex;
    const double ky = -(double)plot.height / ey;
    const double bx = (double)plot.x - (double)extent[0] * kx;
    const double by = (double)plot.y + (double)extent[3] * (double)plot.height / ey;
    double(*m)[3] = out->uv_to_px;
    m[0][0] = kx * (double)(*d)[0][0];
    m[0][1] = kx * (double)(*d)[1][0];
    m[0][2] = kx * (double)(*d)[3][0] + bx;
    m[1][0] = ky * (double)(*d)[0][1];
    m[1][1] = ky * (double)(*d)[1][1];
    m[1][2] = ky * (double)(*d)[3][1] + by;
    const double det = m[0][0] * m[1][1] - m[0][1] * m[1][0];
    if (!isfinite(det) || !(fabs(det) > 0.0))
        return false;
    double(*n)[3] = out->px_to_uv;
    n[0][0] = m[1][1] / det;
    n[0][1] = -m[0][1] / det;
    n[1][0] = -m[1][0] / det;
    n[1][1] = m[0][0] / det;
    n[0][2] = -(n[0][0] * m[0][2] + n[0][1] * m[1][2]);
    n[1][2] = -(n[1][0] * m[0][2] + n[1][1] * m[1][2]);
    out->px_per_unit = sqrt(fabs(det));
    out->pole_px[0] = m[0][2];
    out->pole_px[1] = m[1][2];

    // Drawn region: the scaled angle domain and the annulus above r_origin.
    const double rho0 = out->chain.projection.rho0;
    out->theta[0] = resolved.scaled_x[0];
    out->theta[1] = resolved.scaled_x[1];
    out->full = out->theta[1] - out->theta[0] >= 6.283185307179586 * (1.0 - 1e-12);
    out->rho_in = fmax(0.0, resolved.scaled_y[0] - rho0);
    out->rho_max = resolved.scaled_y[1] - rho0;
    // The panzoom factors, not the extent widths: a pan must not move the drawn radius.
    double zf[2] = {1.0, 1.0};
    _scene_panel_panzoom_zoom(panel, zf);
    out->zoom = sqrt(zf[0] * zf[1]);
    if (!(out->rho_max > 0.0) || !isfinite(out->zoom) || !(out->zoom > 0.0))
        return false;
    out->rho_view = out->rho_max / out->zoom;

    // Navigation-free placement: the same uv -> VIEW fit seen through the view extent instead
    // of the navigation extent, with uv scaled by the zoom so the drawn spine (rho_view) lands
    // on the rest spine (rho_max). Pan and isotropic zoom make it a translation. The guide
    // reserve is measured there, so navigation never moves the plot box.
    out->navigated = memcmp(extent, resolved.view_extent, sizeof(extent)) != 0;
    double(*a)[3] = out->px_to_rest;
    memset(a, 0, sizeof(out->px_to_rest));
    a[0][0] = a[1][1] = 1.0;
    if (out->navigated)
    {
        const double vx = (double)resolved.view_extent[1] - (double)resolved.view_extent[0];
        const double vy = (double)resolved.view_extent[3] - (double)resolved.view_extent[2];
        if (!(fabs(vx) > 0.0) || !(fabs(vy) > 0.0))
            return false;
        const double rkx = (double)plot.width / vx;
        const double rky = -(double)plot.height / vy;
        const double rbx = (double)plot.x - (double)resolved.view_extent[0] * rkx;
        const double rby = (double)plot.y + (double)resolved.view_extent[3] * (double)plot.height / vy;
        const double rm[2][3] = {
            {rkx * (double)(*d)[0][0], rkx * (double)(*d)[1][0], rkx * (double)(*d)[3][0] + rbx},
            {rky * (double)(*d)[0][1], rky * (double)(*d)[1][1], rky * (double)(*d)[3][1] + rby},
        };
        for (uint32_t r = 0; r < 2; r++)
        {
            for (uint32_t c = 0; c < 3; c++)
                a[r][c] = out->zoom * (rm[r][0] * n[0][c] + rm[r][1] * n[1][c]);
            a[r][2] += rm[r][2];
        }
    }

    out->r_in = _axis_scale_inverse(&out->chain.scales[1], out->rho_in + rho0);
    out->r_view = _axis_scale_inverse(&out->chain.scales[1], out->rho_view + rho0);
    const DvzCoordTransformDesc* desc = &panel->coord_transform;
    out->theta_offset = desc->params[DVZ_COORD_POLAR_THETA_OFFSET];
    out->theta_direction = desc->params[DVZ_COORD_POLAR_THETA_DIRECTION] < 0.0 ? -1.0 : 1.0;
    return isfinite(out->r_in) && isfinite(out->r_view) && isfinite(out->rho_view);
}


bool _panel_attach_polar_clipped(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    if (panel == NULL || attach == NULL || attach->coord_space != DVZ_VISUAL_COORD_DATA ||
        panel->coord_transform.kind != DVZ_COORD_TRANSFORM_POLAR)
        return false;
    return !attach->has_generated_role ||
           attach->generated_role == DVZ_GENERATED_VISUAL_DATA_DEFAULT;
}


bool _panel_polar_clip(const DvzPanel* panel, const DvzPanelAttach* attach, DvzPolarClip* out)
{
    ANN(out);
    memset(out, 0, sizeof(*out));
    if (panel == NULL || panel->figure == NULL || !_panel_attach_polar_clipped(panel, attach))
        return false;
    DvzPolarFrame frame = {0};
    if (!_panel_polar_frame(panel, &frame))
        return false;
    // Figure fraction -> figure logical pixels -> projected plane.
    const double fw = (double)panel->figure->width;
    const double fh = (double)panel->figure->height;
    if (!(fw > 0.0) || !(fh > 0.0))
        return false;
    for (uint32_t r = 0; r < 2; r++)
    {
        out->fig_to_uv[r][0] = frame.px_to_uv[r][0] * fw;
        out->fig_to_uv[r][1] = frame.px_to_uv[r][1] * fh;
        out->fig_to_uv[r][2] = frame.px_to_uv[r][2];
    }
    const double two_pi = 6.283185307179586476925286766559;
    out->rho_in = frame.rho_in;
    out->rho_view = frame.rho_view;
    out->theta0 = fmod(frame.theta[0], two_pi);
    if (out->theta0 < 0.0)
        out->theta0 += two_pi;
    out->extent = frame.theta[1] - frame.theta[0];
    out->full = frame.full;
    return true;
}



static bool _panel_coord_to_figure(
    const DvzPanel* panel, DvzPanelCoordSpace from, const double in[2], double figure[2])
{
    if (panel == NULL || !_panel_coord_space_valid(from) || !_panel_coord_finite2(in) ||
        figure == NULL)
    {
        return false;
    }

    DvzRect rect = {0};
    double plot_px[2] = {0};
    switch (from)
    {
    case DVZ_PANEL_COORD_FIGURE_PX:
        figure[0] = in[0];
        figure[1] = in[1];
        return true;

    case DVZ_PANEL_COORD_PANEL_PX:
    case DVZ_PANEL_COORD_INNER_PX:
    case DVZ_PANEL_COORD_PLOT_PX:
        if (!_panel_coord_rect_for_space(panel, from, &rect) ||
            !_panel_coord_local_in_rect(&rect, in))
        {
            return false;
        }
        figure[0] = (double)rect.x + in[0];
        figure[1] = (double)rect.y + in[1];
        return _panel_coord_finite2(figure);

    case DVZ_PANEL_COORD_DATA:
        if (!_panel_coord_data_to_plot_px(panel, in, plot_px) ||
            !dvz_panel_plot_rect_px(panel, &rect) || !_panel_coord_rect_valid(&rect))
        {
            return false;
        }
        figure[0] = (double)rect.x + plot_px[0];
        figure[1] = (double)rect.y + plot_px[1];
        return _panel_coord_finite2(figure);

    case DVZ_PANEL_COORD_VIEW:
        if (!_panel_coord_view_to_plot_px(panel, in, plot_px) ||
            !dvz_panel_plot_rect_px(panel, &rect) || !_panel_coord_rect_valid(&rect))
        {
            return false;
        }
        figure[0] = (double)rect.x + plot_px[0];
        figure[1] = (double)rect.y + plot_px[1];
        return _panel_coord_finite2(figure);

    default:
        return false;
    }
}


static bool _panel_coord_require_target_rect(
    const DvzPanel* panel, DvzPanelCoordSpace from, DvzPanelCoordSpace to, const double figure[2])
{
    if (!_panel_coord_is_pixel_space(from))
        return true;

    DvzPanelCoordSpace bounded_space = to;
    if (to == DVZ_PANEL_COORD_DATA || to == DVZ_PANEL_COORD_VIEW)
        bounded_space = DVZ_PANEL_COORD_PLOT_PX;
    if (!_panel_coord_is_pixel_space(bounded_space) || bounded_space == DVZ_PANEL_COORD_FIGURE_PX)
        return true;

    const int from_rank = _panel_coord_pixel_rank(from);
    const int to_rank = _panel_coord_pixel_rank(bounded_space);
    if (from_rank < 0 || to_rank < 0 || from_rank >= to_rank)
        return true;

    DvzRect rect = {0};
    return _panel_coord_rect_for_space(panel, bounded_space, &rect) &&
           _panel_coord_figure_in_rect(&rect, figure);
}


static bool _panel_coord_from_figure(
    const DvzPanel* panel, DvzPanelCoordSpace from, DvzPanelCoordSpace to, const double figure[2],
    double out[2])
{
    if (panel == NULL || !_panel_coord_space_valid(to) || !_panel_coord_finite2(figure) ||
        out == NULL)
    {
        return false;
    }
    if (!_panel_coord_require_target_rect(panel, from, to, figure))
        return false;

    DvzRect rect = {0};
    double plot_px[2] = {0};
    switch (to)
    {
    case DVZ_PANEL_COORD_FIGURE_PX:
        out[0] = figure[0];
        out[1] = figure[1];
        return true;

    case DVZ_PANEL_COORD_PANEL_PX:
    case DVZ_PANEL_COORD_INNER_PX:
    case DVZ_PANEL_COORD_PLOT_PX:
        if (!_panel_coord_rect_for_space(panel, to, &rect))
            return false;
        out[0] = figure[0] - (double)rect.x;
        out[1] = figure[1] - (double)rect.y;
        return _panel_coord_finite2(out);

    case DVZ_PANEL_COORD_DATA:
        if (!dvz_panel_plot_rect_px(panel, &rect) || !_panel_coord_rect_valid(&rect))
            return false;
        plot_px[0] = figure[0] - (double)rect.x;
        plot_px[1] = figure[1] - (double)rect.y;
        return _panel_coord_plot_px_to_data(panel, plot_px, out);

    case DVZ_PANEL_COORD_VIEW:
        if (!dvz_panel_plot_rect_px(panel, &rect) || !_panel_coord_rect_valid(&rect))
            return false;
        plot_px[0] = figure[0] - (double)rect.x;
        plot_px[1] = figure[1] - (double)rect.y;
        return _panel_coord_plot_px_to_view(panel, plot_px, out);

    default:
        return false;
    }
}


/**
 * Invert one figure pixel through an attachment's drawn geometry into its bound DATA domains.
 *
 * The viewport is the rectangle the attachment is drawn into (its resolved PLOT, PANEL or TARGET
 * viewport, as snapped by draw emission), in logical figure pixels. The pixel maps linearly onto
 * the navigation extent of that viewport, then through the inverse affine DATA -> VIEW model and
 * the inverse scales of the attachment's bound X and Y domains. The affine model and the extent
 * are stored in float32 and evaluated in float64; the scale inverses run in float64.
 *
 * @param panel the panel
 * @param attach the attachment whose bound domains give the scales
 * @param viewport drawn viewport as x, y, width, height in logical figure pixels
 * @param figure_px position in logical figure pixels, top-left origin
 * @param out_data output DATA position
 * @return whether the binding resolves, the viewport is non-empty and the inverse is finite
 */
bool _scene_panel_attach_viewport_to_data(
    DvzPanel* panel, const DvzPanelAttach* attach, const double viewport[4],
    const double figure_px[2], double out_data[2])
{
    if (panel == NULL || attach == NULL || viewport == NULL || out_data == NULL ||
        !_panel_coord_finite2(figure_px) || !_attach_binding_resolved(panel, attach))
        return false;
    if (!isfinite(viewport[0]) || !isfinite(viewport[1]) || !(viewport[2] > 0.0) ||
        !(viewport[3] > 0.0) || !isfinite(viewport[2]) || !isfinite(viewport[3]))
        return false;
    float extent[4] = {0};
    DvzPanelView2DResolved resolved = {0};
    if (!_panel_coord_view_extent(panel, extent) ||
        !_scene_panel_view2d_resolve_at(panel, attach->domain_x, attach->domain_y, &resolved))
        return false;
    const double u = (figure_px[0] - viewport[0]) / viewport[2];
    const double v = (figure_px[1] - viewport[1]) / viewport[3];
    const double view_x = (double)extent[0] + u * ((double)extent[1] - (double)extent[0]);
    const double view_y = (double)extent[3] - v * ((double)extent[3] - (double)extent[2]);
    if (resolved.projected)
    {
        DvzCoordChain chain = {0};
        _attach_coord_chain(panel, attach, &chain);
        const double view[2] = {view_x, view_y};
        return _panel_coord_projected_view_to_data(&resolved, &chain, view, out_data);
    }
    const double sx = (double)resolved.data_to_view[0][0];
    const double sy = (double)resolved.data_to_view[1][1];
    const double tx = (double)resolved.data_to_view[3][0];
    const double ty = (double)resolved.data_to_view[3][1];
    if ((attach->fraction_axis != DVZ_PLOT_FRACTION_AXIS_X &&
         (!isfinite(sx) || fabs(sx) <= PANEL_COORD_EPS)) ||
        (attach->fraction_axis != DVZ_PLOT_FRACTION_AXIS_Y &&
         (!isfinite(sy) || fabs(sy) <= PANEL_COORD_EPS)))
    {
        return false;
    }
    out_data[0] = attach->fraction_axis == DVZ_PLOT_FRACTION_AXIS_X
                      ? u : _attach_scale_inverse(panel, attach, DVZ_DIM_X, (view_x - tx) / sx);
    out_data[1] = attach->fraction_axis == DVZ_PLOT_FRACTION_AXIS_Y
                      ? 1.0 - v : _attach_scale_inverse(panel, attach, DVZ_DIM_Y, (view_y - ty) / sy);
    return _panel_coord_finite2(out_data);
}



/**
 * Convert one 2D point between explicit panel coordinate spaces.
 *
 * @param panel the panel
 * @param from source coordinate space
 * @param to destination coordinate space
 * @param in input point
 * @param out output point
 * @return whether the conversion was supported and finite
 */
bool dvz_panel_transform_point(
    DvzPanel* panel, DvzPanelCoordSpace from, DvzPanelCoordSpace to, const double in[2],
    double out[2])
{
    if (panel == NULL || in == NULL || out == NULL || !_panel_coord_space_valid(from) ||
        !_panel_coord_space_valid(to) || !_panel_coord_finite2(in))
    {
        return false;
    }
    if (from == to)
    {
        out[0] = in[0];
        out[1] = in[1];
        return true;
    }

    if (from == DVZ_PANEL_COORD_DATA && to == DVZ_PANEL_COORD_VIEW)
        return _panel_coord_data_to_view(panel, in, out);
    if (from == DVZ_PANEL_COORD_VIEW && to == DVZ_PANEL_COORD_DATA)
        return _panel_coord_view_to_data(panel, in, out);

    double figure[2] = {0};
    return _panel_coord_to_figure(panel, from, in, figure) &&
           _panel_coord_from_figure(panel, from, to, figure, out);
}


/**
 * Convert a position in a pixel or VIEW coordinate space to panel DATA coordinates.
 *
 * @param panel the panel
 * @param from source coordinate space
 * @param in input point
 * @param out_data output data point
 * @return whether the conversion was supported and finite
 */
bool dvz_panel_position_to_data(
    DvzPanel* panel, DvzPanelCoordSpace from, const double in[2], double out_data[2])
{
    return dvz_panel_transform_point(panel, from, DVZ_PANEL_COORD_DATA, in, out_data);
}


/**
 * Convert a position to DATA values in chosen X and Y domains (ARCH-AXES-2 read-out).
 *
 * The position goes to VIEW through the ordinary conversion (pixel inputs must lie in the plot
 * rectangle), then through the inverse affine model and scales of the chosen domain pair. Both
 * indices 0 is dvz_panel_position_to_data().
 *
 * @param panel the panel
 * @param from source coordinate space
 * @param in input point
 * @param x_index X domain index
 * @param y_index Y domain index
 * @param out output DATA point
 * @return whether the domains exist and the conversion is finite
 */
bool dvz_panel_position_to_domains(
    DvzPanel* panel, DvzPanelCoordSpace from, const double in[2], uint32_t x_index,
    uint32_t y_index, double out[2])
{
    if (panel == NULL || in == NULL || out == NULL)
        return false;
    if (x_index == 0 && y_index == 0)
        return dvz_panel_position_to_data(panel, from, in, out);
    if (!_scene_panel_domain_exists(panel, DVZ_DIM_X, x_index) ||
        !_scene_panel_domain_exists(panel, DVZ_DIM_Y, y_index))
        return false;
    double view[2] = {0};
    if (from == DVZ_PANEL_COORD_VIEW)
    {
        if (!_panel_coord_finite2(in))
            return false;
        view[0] = in[0];
        view[1] = in[1];
    }
    else if (!dvz_panel_transform_point(panel, from, DVZ_PANEL_COORD_VIEW, in, view))
        return false;
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_view2d_resolve_at(panel, x_index, y_index, &resolved))
        return false;
    const double sx = (double)resolved.data_to_view[0][0];
    const double sy = (double)resolved.data_to_view[1][1];
    const double tx = (double)resolved.data_to_view[3][0];
    const double ty = (double)resolved.data_to_view[3][1];
    if (!isfinite(sx) || !isfinite(sy) || fabs(sx) <= PANEL_COORD_EPS ||
        fabs(sy) <= PANEL_COORD_EPS)
        return false;
    out[0] = _axis_scale_inverse(_panel_axis_scale_at(panel, DVZ_DIM_X, x_index), (view[0] - tx) / sx);
    out[1] = _axis_scale_inverse(_panel_axis_scale_at(panel, DVZ_DIM_Y, y_index), (view[1] - ty) / sy);
    return _panel_coord_finite2(out);
}



/**
 * Convert a DATA point in chosen X and Y domains to a position in another panel coordinate space.
 *
 * The forward of dvz_panel_position_to_domains(): the chosen domains' scales and affine model map
 * the point to VIEW, then the ordinary conversion takes VIEW to the destination. Both indices 0 is
 * dvz_panel_transform_point() from DATA.
 *
 * @param panel the panel
 * @param x_index X domain index
 * @param y_index Y domain index
 * @param data input DATA point in the chosen domains
 * @param to destination coordinate space
 * @param out output point
 * @return whether the domains exist and the conversion is finite
 */
bool _scene_panel_domains_to_position(
    DvzPanel* panel, uint32_t x_index, uint32_t y_index, const double data[2],
    DvzPanelCoordSpace to, double out[2])
{
    if (panel == NULL || data == NULL || out == NULL)
        return false;
    if (x_index == 0 && y_index == 0)
        return dvz_panel_transform_point(panel, DVZ_PANEL_COORD_DATA, to, data, out);
    if (!_panel_coord_finite2(data) || !_scene_panel_domain_exists(panel, DVZ_DIM_X, x_index) ||
        !_scene_panel_domain_exists(panel, DVZ_DIM_Y, y_index))
        return false;
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_view2d_resolve_at(panel, x_index, y_index, &resolved))
        return false;
    const double scaled[2] = {
        _axis_scale_forward(_panel_axis_scale_at(panel, DVZ_DIM_X, x_index), data[0]),
        _axis_scale_forward(_panel_axis_scale_at(panel, DVZ_DIM_Y, y_index), data[1]),
    };
    if (!_panel_coord_finite2(scaled))
        return false;
    const double view[2] = {
        (double)resolved.data_to_view[0][0] * scaled[0] + (double)resolved.data_to_view[3][0],
        (double)resolved.data_to_view[1][1] * scaled[1] + (double)resolved.data_to_view[3][1],
    };
    if (!_panel_coord_finite2(view))
        return false;
    if (to == DVZ_PANEL_COORD_DATA)
        return false;
    return dvz_panel_transform_point(panel, DVZ_PANEL_COORD_VIEW, to, view, out);
}



/**
 * Convert a panel DATA point to a position in another panel coordinate space.
 *
 * @param panel the panel
 * @param to destination coordinate space
 * @param data input data point
 * @param out output point
 * @return whether the conversion was supported and finite
 */
bool dvz_panel_data_to_position(
    DvzPanel* panel, DvzPanelCoordSpace to, const double data[2], double out[2])
{
    return dvz_panel_transform_point(panel, DVZ_PANEL_COORD_DATA, to, data, out);
}
