/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene panel view                                                                             */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axis_internal.h"
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define DVZ_PANEL_VIEW2D_DESC_KNOWN_FLAGS 0u
#define DVZ_PANEL_VIEW3D_DESC_KNOWN_FLAGS 0u
#define DVZ_PANEL_DATA_BOX3D_KNOWN_FLAGS  0u


static uint64_t _panel_view_next_revision(uint64_t revision)
{
    return revision == UINT64_MAX ? 1 : revision + 1;
}


static bool _panel_view2d_domain_valid(const double domain[2])
{
    return domain != NULL && isfinite(domain[0]) && isfinite(domain[1]) &&
           fabs(domain[1] - domain[0]) > AXIS_EPS;
}


static bool _panel_view2d_desc_validate(const DvzPanelView2DDesc* desc)
{
    if (desc == NULL)
        return true;
    if (!DVZ_STRUCT_VALID(desc, DvzPanelView2DDesc, DVZ_PANEL_VIEW2D_DESC_KNOWN_FLAGS))
    {
        log_error("invalid panel 2D view descriptor ABI");
        return false;
    }
    if (desc->mode == DVZ_PANEL_VIEW2D_NONE)
        return true;
    if (desc->mode != DVZ_PANEL_VIEW2D_CONTAIN)
        return false;
    if (desc->aspect != DVZ_PANEL_VIEW2D_ASPECT_FREE &&
        desc->aspect != DVZ_PANEL_VIEW2D_ASPECT_EQUAL)
        return false;
    if (!isfinite(desc->padding) || desc->padding < 0.0)
        return false;
    if (desc->has_domain_x && !_panel_view2d_domain_valid(desc->domain_x))
        return false;
    if (desc->has_domain_y && !_panel_view2d_domain_valid(desc->domain_y))
        return false;
    return true;
}


static bool _panel_view3d_desc_validate(const DvzPanelView3DDesc* desc)
{
    if (desc == NULL)
        return true;
    if (!DVZ_STRUCT_VALID(desc, DvzPanelView3DDesc, DVZ_PANEL_VIEW3D_DESC_KNOWN_FLAGS))
    {
        log_error("invalid panel 3D view descriptor ABI");
        return false;
    }
    return true;
}


void _scene_panel_view_dirty(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    panel->view2d_revision = _panel_view_next_revision(panel->view2d_revision);
    DvzAxis* x_axis = _panel_axis_slot(panel, DVZ_DIM_X);
    DvzAxis* y_axis = _panel_axis_slot(panel, DVZ_DIM_Y);
    if (x_axis != NULL && x_axis->panel != NULL)
        _axis_mark_view_dirty(x_axis);
    if (y_axis != NULL && y_axis->panel != NULL)
        _axis_mark_view_dirty(y_axis);
    _scene_notify_query_input_changed(panel->figure);
}


void _scene_panel_view3d_dirty(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    panel->view3d_revision = _panel_view_next_revision(panel->view3d_revision);
    _scene_notify_query_input_changed(panel->figure);
}


/**
 * Return finite ordered data-domain endpoints for one dimension.
 *
 * @param domain the source domain
 * @param out_min output minimum
 * @param out_max output maximum
 * @return whether the domain was valid
 */
static bool _scene_panel_domain_endpoints(
    const DvzDataDomain* domain, double* out_min, double* out_max)
{
    ANN(domain);
    ANN(out_min);
    ANN(out_max);
    if (
        !isfinite(domain->min) || !isfinite(domain->max) ||
        fabs(domain->max - domain->min) <= AXIS_EPS)
        return false;
    *out_min = domain->min;
    *out_max = domain->max;
    return true;
}


static void _scene_panel_expand_ordered_domain(double* first, double* second, double padding)
{
    ANN(first);
    ANN(second);
    if (*second >= *first)
    {
        *first -= padding;
        *second += padding;
    }
    else
    {
        *first += padding;
        *second -= padding;
    }
}


static void _scene_panel_set_ordered_span(
    double center, double span, bool reversed, double* first, double* second)
{
    ANN(first);
    ANN(second);
    double lo = center - 0.5 * span;
    double hi = center + 0.5 * span;
    if (reversed)
    {
        *first = hi;
        *second = lo;
    }
    else
    {
        *first = lo;
        *second = hi;
    }
}


/**
 * Resolve the source data domains for one panel view.
 *
 * @param panel the panel
 * @param out_x output X domain
 * @param out_y output Y domain
 * @return whether the domains were resolved
 */
bool _scene_panel_source_domains(const DvzPanel* panel, DvzDataDomain* out_x, DvzDataDomain* out_y)
{
    ANN(panel);
    ANN(out_x);
    ANN(out_y);
    *out_x = (DvzDataDomain){.min = -1.0, .max = +1.0};
    *out_y = (DvzDataDomain){.min = -1.0, .max = +1.0};

    const DvzAxis* x_axis = &panel->axes[DVZ_DIM_X];
    const DvzAxis* y_axis = &panel->axes[DVZ_DIM_Y];
    if (panel->view2d_domain_x_set)
        *out_x = panel->view2d_domain_x;
    else if (x_axis->panel != NULL && x_axis->domain_set)
        *out_x = x_axis->domain;
    if (panel->view2d_domain_y_set)
        *out_y = panel->view2d_domain_y;
    else if (y_axis->panel != NULL && y_axis->domain_set)
        *out_y = y_axis->domain;
    return true;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzPanelView2DDesc dvz_panel_view2d_desc(void)
{
    return (DvzPanelView2DDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzPanelView2DDesc),
        .mode = DVZ_PANEL_VIEW2D_CONTAIN,
        .aspect = DVZ_PANEL_VIEW2D_ASPECT_FREE,
        .padding = 0.0,
        .domain_x = {-1.0, +1.0},
        .domain_y = {-1.0, +1.0},
        .has_domain_x = false,
        .has_domain_y = false,
    };
}


DvzResult dvz_panel_set_view2d(DvzPanel* panel, const DvzPanelView2DDesc* desc)
{
    if (panel == NULL)
        return -1;
    if (desc == NULL)
    {
        if (_scene_panel_has_mixed_geometry(panel))
            return DVZ_ERROR;
        panel->pan_reserve = (DvzPanReserve){0};
        panel->view2d_enabled = false;
        if (panel->active_view_kind == DVZ_PANEL_VIEW_KIND_2D)
            panel->active_view_kind = DVZ_PANEL_VIEW_KIND_NONE;
        _scene_panel_view_dirty(panel);
        return 0;
    }
    if (!_panel_view2d_desc_validate(desc))
        return -1;
    if (desc->mode == DVZ_PANEL_VIEW2D_NONE)
        return dvz_panel_set_view2d(panel, NULL);
    if (desc->aspect == DVZ_PANEL_VIEW2D_ASPECT_EQUAL &&
        (_scene_panel_twin_axis(panel, DVZ_DIM_X) != NULL ||
         _scene_panel_twin_axis(panel, DVZ_DIM_Y) != NULL))
    {
        log_error("axis.twin_aspect: equal aspect is refused on a panel with a twin domain");
        return -1;
    }
    // Validate both requested domains before any change, so a refusal (for example the POLAR
    // r_origin guard on Y) leaves the view settings and the X domain unchanged (PA2).
    if ((desc->has_domain_x &&
         !_panel_domain_settable(panel, DVZ_DIM_X, desc->domain_x[0], desc->domain_x[1])) ||
        (desc->has_domain_y &&
         !_panel_domain_settable(panel, DVZ_DIM_Y, desc->domain_y[0], desc->domain_y[1])))
        return -1;

    panel->pan_reserve = (DvzPanReserve){0};
    panel->view2d = *desc;
    panel->view2d_enabled = true;
    panel->active_view_kind = DVZ_PANEL_VIEW_KIND_2D;
    if (desc->has_domain_x &&
        dvz_panel_set_domain(panel, DVZ_DIM_X, desc->domain_x[0], desc->domain_x[1]) != 0)
    {
        return -1;
    }
    if (desc->has_domain_y &&
        dvz_panel_set_domain(panel, DVZ_DIM_Y, desc->domain_y[0], desc->domain_y[1]) != 0)
    {
        return -1;
    }
    _scene_panel_view_dirty(panel);
    return 0;
}


/**
 * Clear a panel 2D view policy without changing the current axis domains.
 *
 * @param panel the panel
 */
DvzResult dvz_panel_clear_view2d(DvzPanel* panel)
{
    if (panel == NULL)
        return DVZ_ERROR;
    if (_scene_panel_has_mixed_geometry(panel))
        return DVZ_ERROR;
    panel->pan_reserve = (DvzPanReserve){0};
    panel->view2d_enabled = false;
    if (panel->active_view_kind == DVZ_PANEL_VIEW_KIND_2D)
        panel->active_view_kind = DVZ_PANEL_VIEW_KIND_NONE;
    _scene_panel_view_dirty(panel);
    return DVZ_OK;
}


/**
 * Return the current resolved panel VIEW extent before panzoom.
 *
 * @param panel the panel
 * @param out output extent as xmin, xmax, ymin, ymax
 * @return whether the extent was written
 */
bool dvz_panel_view2d_extent(DvzPanel* panel, float out[4])
{
    if (panel == NULL || out == NULL)
        return false;
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_view2d_resolve(panel, &resolved))
        return false;
    out[0] = resolved.view_extent[0];
    out[1] = resolved.view_extent[1];
    out[2] = resolved.view_extent[2];
    out[3] = resolved.view_extent[3];
    return true;
}


bool dvz_panel_view2d_state(const DvzPanel* panel, DvzPanelView2DState* out)
{
    if (panel == NULL || out == NULL)
        return false;
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_view2d_resolve(panel, &resolved))
        return false;
    *out = (DvzPanelView2DState){
        DVZ_STRUCT_INIT_FIELDS(DvzPanelView2DState),
        .view_id = panel->view2d_id,
        .revision = panel->view2d_revision,
        .enabled = panel->view2d_enabled,
        .mode = panel->view2d.mode,
        .aspect = panel->view2d.aspect,
        .padding = panel->view2d.padding,
        .has_domain_x = panel->view2d_domain_x_set,
        .has_domain_y = panel->view2d_domain_y_set,
    };
    DvzDataDomain source_x = {
        .min = _panel_scale_inverse(panel, DVZ_DIM_X, resolved.scaled_x[0]),
        .max = _panel_scale_inverse(panel, DVZ_DIM_X, resolved.scaled_x[1]),
    };
    DvzDataDomain source_y = {
        .min = _panel_scale_inverse(panel, DVZ_DIM_Y, resolved.scaled_y[0]),
        .max = _panel_scale_inverse(panel, DVZ_DIM_Y, resolved.scaled_y[1]),
    };
    out->has_valid_source_x =
        _scene_panel_domain_endpoints(&source_x, &out->domain_x[0], &out->domain_x[1]);
    out->has_valid_source_y =
        _scene_panel_domain_endpoints(&source_y, &out->domain_y[0], &out->domain_y[1]);
    for (uint32_t i = 0; i < 4; i++)
        out->view_extent[i] = resolved.view_extent[i];
    glm_mat4_copy(resolved.data_to_view, out->data_to_view);
    return true;
}


DvzPanelView3DDesc dvz_panel_view3d_desc(void)
{
    DvzCameraDesc camera = dvz_camera_desc();
    DvzPanelView3DDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzPanelView3DDesc),
        .view = camera.view,
        .projection = camera.projection,
    };
    return desc;
}


DvzResult dvz_panel_set_view3d_desc(DvzPanel* panel, const DvzPanelView3DDesc* desc)
{
    if (panel == NULL)
        return -1;
    if (desc == NULL)
    {
        if (panel->camera != NULL)
        {
            dvz_camera_destroy(panel->camera);
            panel->camera = NULL;
        }
        if (panel->active_view_kind == DVZ_PANEL_VIEW_KIND_3D)
            panel->active_view_kind = DVZ_PANEL_VIEW_KIND_NONE;
        _scene_panel_view3d_dirty(panel);
        return 0;
    }
    if (_scene_panel_has_mixed_geometry(panel))
        return DVZ_ERROR;
    if (!_panel_view3d_desc_validate(desc))
        return -1;
    if (_panel_projected(panel))
    {
        log_error("coord.projection.panel_3d: a projected panel cannot get a 3D view");
        return -1;
    }
    DvzCameraDesc camera = {
        DVZ_STRUCT_INIT_FIELDS(DvzCameraDesc),
        .view = desc->view,
        .projection = desc->projection,
    };
    if (dvz_panel_set_camera_desc(panel, &camera) != 0)
        return -1;
    panel->active_view_kind = DVZ_PANEL_VIEW_KIND_3D;
    return 0;
}


bool dvz_panel_view3d_state(DvzPanel* panel, DvzPanelView3DState* out)
{
    if (panel == NULL || out == NULL)
        return false;
    // Build the record in a local and copy it out: callers (ctypes, wasm) may pass storage with
    // only the record's natural alignment.
    DvzPanelView3DState state = {
        DVZ_STRUCT_INIT_FIELDS(DvzPanelView3DState),
        .view_id = panel->view3d_id,
        .revision = panel->view3d_revision,
        .enabled = panel->camera != NULL,
    };
    mat4 identity = GLM_MAT4_IDENTITY_INIT;
    memcpy(state.model_matrix, identity, sizeof(state.model_matrix));
    memcpy(state.view_matrix, identity, sizeof(state.view_matrix));
    memcpy(state.projection_matrix, identity, sizeof(state.projection_matrix));
    if (panel->camera != NULL)
    {
        // The reported projection uses the plot-rectangle aspect it draws with.
        _scene_panel_sync_camera_viewport(panel);
        dvz_camera_get_view(panel->camera, &state.view);
        dvz_camera_get_projection(panel->camera, &state.projection);
        if (dvz_camera_get_orthographic_bounds(
                panel->camera, &state.orthographic_bounds[0], &state.orthographic_bounds[1],
                &state.orthographic_bounds[2], &state.orthographic_bounds[3],
                &state.orthographic_bounds[4], &state.orthographic_bounds[5]) == 0)
        {
            state.has_explicit_orthographic_bounds = true;
        }
        // The matrices the panel draws with, including the arcball rotation (ARCH-3D-1, 3D-1).
        DvzMVP mvp = {0};
        _scene_panel_apply_mvp(panel, &mvp);
        memcpy(state.model_matrix, mvp.model, sizeof(state.model_matrix));
        memcpy(state.view_matrix, mvp.view, sizeof(state.view_matrix));
        memcpy(state.projection_matrix, mvp.proj, sizeof(state.projection_matrix));
    }
    memcpy(out, &state, sizeof(state));
    return true;
}



/*************************************************************************************************/
/*  3D DATA box                                                                                  */
/*************************************************************************************************/

/**
 * Return whether a 3D DATA box descriptor is valid.
 *
 * @param box the descriptor
 * @return whether the descriptor has the current ABI, finite increasing limits and a positive
 *         finite box aspect
 */
static bool _panel_data_box3d_validate(const DvzPanelDataBox3D* box)
{
    ANN(box);
    if (!DVZ_STRUCT_VALID(box, DvzPanelDataBox3D, DVZ_PANEL_DATA_BOX3D_KNOWN_FLAGS))
    {
        log_error("invalid 3D data box descriptor ABI");
        return false;
    }
    for (uint32_t i = 0; i < 3; i++)
    {
        double lo = box->limits[i][0];
        double hi = box->limits[i][1];
        if (!isfinite(lo) || !isfinite(hi))
        {
            log_error("3D data box limits must be finite (axis %u)", i);
            return false;
        }
        if (!(lo < hi))
        {
            log_error("3D data box limits must satisfy lo < hi in v1 (axis %u)", i);
            return false;
        }
        if (!isfinite(hi - lo))
        {
            log_error("3D data box range overflows (axis %u)", i);
            return false;
        }
        double aspect = box->box_aspect[i];
        if (!isfinite(aspect) || !(aspect > 0.0))
        {
            log_error("3D data box aspect must be finite and positive (axis %u)", i);
            return false;
        }
        double scale = aspect / (hi - lo);
        if (!isfinite(scale) || !(scale > 0.0))
        {
            log_error("3D data box scale is degenerate (axis %u)", i);
            return false;
        }
        // The draw matrix is float32: its scale must stay a normal float and its translation
        // finite, or DATA visuals would vanish while the float64 overlay still draws.
        const float scale32 = (float)scale;
        const float shift32 = (float)(-lo * scale);
        if (fpclassify(scale32) != FP_NORMAL || !isfinite(shift32))
        {
            log_error("3D data box scale is not representable in float32 (axis %u)", i);
            return false;
        }
    }
    return true;
}


DvzPanelDataBox3D dvz_panel_data_box3d_desc(void)
{
    return (DvzPanelDataBox3D){
        DVZ_STRUCT_INIT_FIELDS(DvzPanelDataBox3D),
        .limits = {{0.0, 1.0}, {0.0, 1.0}, {0.0, 1.0}},
        .box_aspect = {1.0, 1.0, 1.0},
    };
}


DvzResult dvz_panel_set_data_box3d(DvzPanel* panel, const DvzPanelDataBox3D* box)
{
    if (panel == NULL)
        return DVZ_ERROR;
    if (box == NULL)
    {
        if (!panel->has_data_box3d)
            return DVZ_OK;
        panel->has_data_box3d = false;
        memset(&panel->data_box3d, 0, sizeof(panel->data_box3d));
    }
    else
    {
        if (panel->camera == NULL)
        {
            log_error("dvz_panel_set_data_box3d() needs a panel with a 3D camera");
            return DVZ_ERROR;
        }
        if (!_panel_data_box3d_validate(box))
            return DVZ_ERROR;
        if (panel->has_data_box3d && memcmp(&panel->data_box3d, box, sizeof(*box)) == 0)
            return DVZ_OK;
        panel->data_box3d = *box;
        panel->has_data_box3d = true;
    }
    panel->data_box3d_revision++;
    // Every DATA attachment of the panel draws through the box: refresh the attachment MVPs and
    // the query fingerprint.
    _scene_panel_view3d_dirty(panel);
    _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}


bool dvz_panel_data_box3d(const DvzPanel* panel, DvzPanelDataBox3D* out)
{
    if (panel == NULL || out == NULL || !panel->has_data_box3d)
        return false;
    *out = panel->data_box3d;
    return true;
}


/**
 * Return whether a panel maps its DATA attachments through a 3D DATA box.
 *
 * @param panel the panel
 * @return whether the panel has a camera and a DATA box
 */
bool _scene_panel_has_active_data_box3d(const DvzPanel* panel)
{
    return panel != NULL && panel->camera != NULL && panel->has_data_box3d;
}


/**
 * Map one DATA point into the world space of a 3D DATA box, in float64.
 *
 * @param box a valid DATA box
 * @param in DATA point
 * @param out world point
 */
void _scene_data_box3d_to_world(const DvzPanelDataBox3D* box, const double in[3], double out[3])
{
    ANN(box);
    ANN(in);
    ANN(out);
    for (uint32_t i = 0; i < 3; i++)
    {
        double lo = box->limits[i][0];
        double hi = box->limits[i][1];
        out[i] = (in[i] - lo) / (hi - lo) * box->box_aspect[i];
    }
}


/**
 * Build the float64 DATA-to-world matrix of a 3D DATA box (column-major, cglm layout).
 *
 * @param box a valid DATA box
 * @param out destination matrix
 */
void _scene_data_box3d_matrix(const DvzPanelDataBox3D* box, double out[4][4])
{
    ANN(box);
    ANN(out);
    memset(out, 0, sizeof(double[4][4]));
    for (uint32_t i = 0; i < 3; i++)
    {
        double lo = box->limits[i][0];
        double hi = box->limits[i][1];
        double scale = box->box_aspect[i] / (hi - lo);
        out[i][i] = scale;
        out[3][i] = -lo * scale;
    }
    out[3][3] = 1.0;
}


/**
 * Resolve one panel's 2D VIEW and DATA mapping state.
 *
 * @param panel the panel
 * @param out output resolved state
 * @return whether the view was resolved
 */
bool _scene_panel_view2d_resolve(const DvzPanel* panel, DvzPanelView2DResolved* out)
{
    ANN(panel);
    ANN(out);
    out->view_extent[0] = -1.0f;
    out->view_extent[1] = +1.0f;
    out->view_extent[2] = -1.0f;
    out->view_extent[3] = +1.0f;
    out->scaled_x[0] = -1.0;
    out->scaled_x[1] = +1.0;
    out->scaled_y[0] = -1.0;
    out->scaled_y[1] = +1.0;
    glm_mat4_identity(out->data_to_view);
    // A reused output never keeps the projected state of an earlier resolve.
    out->projected = false;
    out->theta_min = 0.0;
    out->rho_max = 0.0;

    DvzDataDomain source_x = {0};
    DvzDataDomain source_y = {0};
    if (!_scene_panel_source_domains(panel, &source_x, &source_y))
        return false;

    // DATA domains enter scaled space here; padding, aspect and the affine view act on scaled
    // values, so a log view never reaches x <= 0.
    _panel_scale_domain(panel, DVZ_DIM_X, source_x.min, source_x.max, &source_x.min, &source_x.max);
    _panel_scale_domain(panel, DVZ_DIM_Y, source_y.min, source_y.max, &source_y.min, &source_y.max);

    double xmin = 0.0, xmax = 0.0, ymin = 0.0, ymax = 0.0;
    if (
        !_scene_panel_domain_endpoints(&source_x, &xmin, &xmax) ||
        !_scene_panel_domain_endpoints(&source_y, &ymin, &ymax))
    {
        return false;
    }

    // Projected panels fit the bounding box of the projected sector, after the theta rotation
    // and mirror, instead of the scaled domains.
    DvzCoordProjectedFit fit = {0};
    const bool projected = _panel_projected(panel);
    if (projected)
    {
        const double sx[2] = {xmin, xmax};
        const double sy[2] = {ymin, ymax};
        if (!_panel_projected_fit(panel, sx, sy, &fit))
            return false;
        // A rotation drag keeps the box of its start: the plot is refitted when it ends.
        if (panel->polar_fit_frozen)
            memcpy(fit.box, panel->polar_frozen_box, sizeof(fit.box));
        out->projected = true;
        out->theta_min = fit.theta_min;
        out->rho_max = fit.rho_max;
        xmin = fit.box[0];
        xmax = fit.box[1];
        ymin = fit.box[2];
        ymax = fit.box[3];
    }

    const bool x_reversed = xmax < xmin;
    const bool y_reversed = ymax < ymin;
    double x_span = fabs(xmax - xmin);
    double y_span = fabs(ymax - ymin);
    if (panel->view2d_enabled)
    {
        const double pad = panel->view2d.padding * fmax(x_span, y_span);
        _scene_panel_expand_ordered_domain(&xmin, &xmax, pad);
        _scene_panel_expand_ordered_domain(&ymin, &ymax, pad);
        x_span = fabs(xmax - xmin);
        y_span = fabs(ymax - ymin);
    }

    // Projected panels always keep an equal aspect (a circle stays round).
    const bool equal_aspect =
        projected ||
        (panel->view2d_enabled && panel->view2d.aspect == DVZ_PANEL_VIEW2D_ASPECT_EQUAL);
    if (equal_aspect)
    {
        DvzRect plot = {0};
        if (!dvz_panel_plot_rect_px(panel, &plot) || plot.width <= 0.0f || plot.height <= 0.0f)
            return false;
        const double plot_aspect = (double)plot.width / (double)plot.height;
        const double data_aspect = x_span / y_span;
        if (!isfinite(plot_aspect) || !(plot_aspect > 0.0) || !isfinite(data_aspect) ||
            !(data_aspect > 0.0))
        {
            return false;
        }
        if (data_aspect < plot_aspect)
        {
            const double target_span = y_span * plot_aspect;
            const double center = 0.5 * (xmin + xmax);
            _scene_panel_set_ordered_span(center, target_span, x_reversed, &xmin, &xmax);
            x_span = target_span;
        }
        else if (data_aspect > plot_aspect)
        {
            const double target_span = x_span / plot_aspect;
            const double center = 0.5 * (ymin + ymax);
            _scene_panel_set_ordered_span(center, target_span, y_reversed, &ymin, &ymax);
            y_span = target_span;
        }

        if (plot_aspect >= 1.0)
        {
            out->view_extent[0] = (float)-plot_aspect;
            out->view_extent[1] = (float)+plot_aspect;
            out->view_extent[2] = -1.0f;
            out->view_extent[3] = +1.0f;
        }
        else
        {
            out->view_extent[0] = -1.0f;
            out->view_extent[1] = +1.0f;
            out->view_extent[2] = (float)(-1.0 / plot_aspect);
            out->view_extent[3] = (float)(+1.0 / plot_aspect);
        }
    }

    if (projected)
    {
        out->scaled_x[0] = source_x.min;
        out->scaled_x[1] = source_x.max;
        out->scaled_y[0] = source_y.min;
        out->scaled_y[1] = source_y.max;
    }
    else
    {
        out->scaled_x[0] = xmin;
        out->scaled_x[1] = xmax;
        out->scaled_y[0] = ymin;
        out->scaled_y[1] = ymax;
    }

    const double data_x_span = (double)out->view_extent[1] - (double)out->view_extent[0];
    const double data_y_span = (double)out->view_extent[3] - (double)out->view_extent[2];
    const double sx = data_x_span / (xmax - xmin);
    const double sy = data_y_span / (ymax - ymin);
    const double tx = (double)out->view_extent[0] - sx * xmin;
    const double ty = (double)out->view_extent[2] - sy * ymin;
    if (
        !isfinite(sx) || !isfinite(sy) || !isfinite(tx) || !isfinite(ty) ||
        fabs(sx) > (double)FLT_MAX || fabs(sy) > (double)FLT_MAX ||
        fabs(tx) > (double)FLT_MAX || fabs(ty) > (double)FLT_MAX)
    {
        return false;
    }

    if (projected)
    {
        // VIEW = fit * R(theta_offset) * diag(1, theta_direction) * (u, v).
        const double c = cos(fit.theta_offset);
        const double sn = sin(fit.theta_offset);
        const double dir = fit.theta_direction;
        out->data_to_view[0][0] = (float)(sx * c);
        out->data_to_view[1][0] = (float)(-sx * sn * dir);
        out->data_to_view[0][1] = (float)(sy * sn);
        out->data_to_view[1][1] = (float)(sy * c * dir);
        out->data_to_view[3][0] = (float)tx;
        out->data_to_view[3][1] = (float)ty;
        return true;
    }
    out->data_to_view[0][0] = (float)sx;
    out->data_to_view[1][1] = (float)sy;
    out->data_to_view[3][0] = (float)tx;
    out->data_to_view[3][1] = (float)ty;
    return true;
}


/**
 * Resolve the 2D VIEW and DATA mapping of one domain pair of a panel.
 *
 * Domain 0 of both dimensions is the panel's primary mapping. A twin domain (index 1) is fitted
 * to the same VIEW box: its scaled endpoints take the VIEW positions of the primary domain's
 * scaled endpoints, so padding and the shared panzoom act on every domain alike (ARCH-AXES-2,
 * SHARED_FOUNDATIONS section 7). Twins are refused under equal aspect, so only padding applies.
 *
 * @param panel the panel
 * @param x_index X domain index
 * @param y_index Y domain index
 * @param out output resolved state for that pair
 * @return whether both domains exist and the mapping was resolved
 */
bool _scene_panel_view2d_resolve_at(
    const DvzPanel* panel, uint32_t x_index, uint32_t y_index, DvzPanelView2DResolved* out)
{
    ANN(panel);
    ANN(out);
    if (!_scene_panel_view2d_resolve(panel, out))
        return false;
    if (x_index == 0 && y_index == 0)
        return true;
    if (!_scene_panel_domain_exists(panel, DVZ_DIM_X, x_index) ||
        !_scene_panel_domain_exists(panel, DVZ_DIM_Y, y_index))
        return false;

    DvzDataDomain source[2] = {{0}};
    if (!_scene_panel_source_domains(panel, &source[0], &source[1]))
        return false;
    const uint32_t index[2] = {x_index, y_index};
    for (uint32_t d = 0; d < 2; d++)
    {
        if (index[d] == 0)
            continue;
        const DvzDim dim = d == 0 ? DVZ_DIM_X : DVZ_DIM_Y;
        const DvzAxis* twin = _scene_panel_twin_axis(panel, dim);
        ANN(twin);
        DvzDataDomain tsrc = twin->domain_set ? twin->domain
                                              : (DvzDataDomain){.min = -1.0, .max = +1.0};
        double p0 = 0.0, p1 = 0.0, t0 = 0.0, t1 = 0.0, pa = 0.0, pb = 0.0, ta = 0.0, tb = 0.0;
        _panel_scale_domain(panel, dim, source[d].min, source[d].max, &pa, &pb);
        _axis_scale_domain_with(
            _panel_axis_scale_at(panel, dim, 1), tsrc.min, tsrc.max, &ta, &tb);
        DvzDataDomain ps = {.min = pa, .max = pb};
        DvzDataDomain ts = {.min = ta, .max = tb};
        if (!_scene_panel_domain_endpoints(&ps, &p0, &p1) ||
            !_scene_panel_domain_endpoints(&ts, &t0, &t1))
            return false;
        double* scaled = d == 0 ? out->scaled_x : out->scaled_y;
        // Same normalized position in the primary and twin scaled ranges.
        const double k = (t1 - t0) / (p1 - p0);
        scaled[0] = t0 + (scaled[0] - p0) * k;
        scaled[1] = t0 + (scaled[1] - p0) * k;
        const double vmin = (double)out->view_extent[2 * d + 0];
        const double vmax = (double)out->view_extent[2 * d + 1];
        const double sc = (vmax - vmin) / (scaled[1] - scaled[0]);
        const double tr = vmin - sc * scaled[0];
        if (!isfinite(sc) || !isfinite(tr) || fabs(sc) > (double)FLT_MAX ||
            fabs(tr) > (double)FLT_MAX)
            return false;
        out->data_to_view[d][d] = (float)sc;
        out->data_to_view[3][d] = (float)tr;
    }
    return true;
}



/**
 * Resolve the 2D mapping of the domain one axis draws (its own domain on its dimension, the
 * primary domain on the other).
 *
 * @param axis the axis
 * @param out output resolved state
 * @return whether the mapping was resolved
 */
bool _scene_axis_view2d_resolve(const DvzAxis* axis, DvzPanelView2DResolved* out)
{
    ANN(axis);
    ANN(out);
    if (axis->panel == NULL)
        return false;
    const uint32_t index = axis->role == DVZ_AXIS_ROLE_TWIN ? axis->domain_index : 0;
    return _scene_panel_view2d_resolve_at(
        axis->panel, axis->dim == DVZ_DIM_X ? index : 0, axis->dim == DVZ_DIM_Y ? index : 0, out);
}



/**
 * Build the affine DATA -> VIEW model of one domain pair of a 2D panel.
 *
 * @param panel the panel
 * @param x_index X domain index
 * @param y_index Y domain index
 * @param out destination matrix
 * @return whether the transform was resolved
 */
bool _scene_panel_data_model_at(
    const DvzPanel* panel, uint32_t x_index, uint32_t y_index, mat4 out)
{
    ANN(panel);
    ANN(out);
    if (x_index == 0 && y_index == 0)
        return _scene_panel_data_model(panel, out);
    glm_mat4_identity(out);
    DvzPanelView2DResolved view = {0};
    if (_scene_panel_has_active_data_box3d(panel) ||
        !_scene_panel_view2d_resolve_at(panel, x_index, y_index, &view))
        return false;
    glm_mat4_copy(view.data_to_view, out);
    return true;
}



/**
 * Build the affine DATA -> VIEW model of the domain one axis draws.
 *
 * @param axis the axis
 * @param out destination matrix
 * @return whether the transform was resolved
 */
bool _scene_axis_data_model(const DvzAxis* axis, mat4 out)
{
    ANN(axis);
    ANN(out);
    glm_mat4_identity(out);
    if (axis->panel == NULL)
        return false;
    if (axis->role != DVZ_AXIS_ROLE_TWIN)
        return _scene_panel_data_model(axis->panel, out);
    DvzPanelView2DResolved view = {0};
    if (!_scene_axis_view2d_resolve(axis, &view))
        return false;
    glm_mat4_copy(view.data_to_view, out);
    return true;
}



/**
 * Build the affine DATA-space to VIEW-space model matrix for one panel.
 *
 * @param panel the panel
 * @param out destination matrix
 * @return whether the transform was resolved
 */
bool _scene_panel_data_model(const DvzPanel* panel, mat4 out)
{
    ANN(panel);
    ANN(out);
    glm_mat4_identity(out);
    if (_scene_panel_has_active_data_box3d(panel))
    {
        // 3D panels with a DATA box: DATA -> box world space, before the camera (ARCH-3D-1).
        double box[4][4] = {{0}};
        _scene_data_box3d_matrix(&panel->data_box3d, box);
        for (uint32_t c = 0; c < 4; c++)
            for (uint32_t r = 0; r < 4; r++)
                out[c][r] = (float)box[c][r];
        return true;
    }
    DvzPanelView2DResolved view = {0};
    if (!_scene_panel_view2d_resolve(panel, &view))
        return false;
    glm_mat4_copy(view.data_to_view, out);
    return true;
}
