/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Panel coordinate projections (ARCH-XFORM-1 X1)                                               */
/*************************************************************************************************/

/*
 * A 2D panel may carry one coordinate projection, applied on the CPU in float64 after the
 * per-axis scales (Stage A) and before the affine fit (Stage B). The registry has one entry,
 * POLAR (Matplotlib PolarTransform): X is the angle in radians, Y the radius,
 * rho = f_r(r) - f_r(r_origin), (u, v) = (rho cos theta, rho sin theta), rho < 0 hidden.
 * theta_offset and theta_direction rotate and mirror the projected plane inside the affine fit,
 * so they never rebuild geometry. Spec: spec/scene/pipeline/TRANSFORM_PIPELINE.md
 * "Coordinate Transform Stage".
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "core/coord_transform_internal.h"

#include <math.h>
#include <string.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axis_internal.h"
#include "core/axis_scale_internal.h"
#include "core/scene_notify_internal.h"
#include "registry/registry.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define COORD_TWO_PI    6.283185307179586476925286766559
#define COORD_HALF_PI   1.5707963267948966192313216916398
#define COORD_FULL_TURN (COORD_TWO_PI * (1.0 - 1e-12))



/*************************************************************************************************/
/*  Hashing                                                                                      */
/*************************************************************************************************/

static uint64_t _coord_hash(uint64_t h, const void* data, size_t size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    for (size_t i = 0; i < size; i++)
    {
        h ^= bytes[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}



/*************************************************************************************************/
/*  Registry                                                                                     */
/*************************************************************************************************/

bool _coord_transform_desc_valid(const DvzCoordTransformDesc* desc, bool log)
{
    if (!DVZ_STRUCT_VALID(desc, DvzCoordTransformDesc, 0u) || desc->_reserved != 0)
    {
        if (log)
            log_error("coord.transform.invalid: invalid coordinate transform descriptor ABI");
        return false;
    }
    switch (desc->kind)
    {
    case DVZ_COORD_TRANSFORM_NONE:
        for (uint32_t i = 0; i < 8; i++)
        {
            // The default descriptor carries NaN in the POLAR r_origin slot.
            if (i == DVZ_COORD_POLAR_R_ORIGIN && isnan(desc->params[i]))
                continue;
            if (desc->params[i] != 0.0)
            {
                if (log)
                    log_error("coord.transform.invalid: NONE takes no parameters");
                return false;
            }
        }
        return true;
    case DVZ_COORD_TRANSFORM_POLAR:
        break;
    default:
        if (log)
            log_error("coord.transform.invalid: unknown coordinate transform kind %d", desc->kind);
        return false;
    }

    const double offset = desc->params[DVZ_COORD_POLAR_THETA_OFFSET];
    const double direction = desc->params[DVZ_COORD_POLAR_THETA_DIRECTION];
    const double origin = desc->params[DVZ_COORD_POLAR_R_ORIGIN];
    if (!isfinite(offset) || fabs(offset) > DVZ_COORD_POLAR_THETA_MAX)
    {
        if (log)
            log_error("coord.transform.invalid: POLAR theta_offset must be finite");
        return false;
    }
    if (direction != 0.0 && direction != 1.0 && direction != -1.0)
    {
        if (log)
            log_error("coord.transform.invalid: POLAR theta_direction must be -1, 0 or +1");
        return false;
    }
    if (isinf(origin))
    {
        if (log)
            log_error("coord.transform.invalid: POLAR r_origin must be finite or NaN");
        return false;
    }
    for (uint32_t i = 3; i < 8; i++)
    {
        if (desc->params[i] != 0.0)
        {
            if (log)
                log_error(
                    "coord.transform.invalid: POLAR parameter %u is reserved and must be 0", i);
            return false;
        }
    }
    return true;
}



DvzCoordTransformDesc _coord_transform_canonical(const DvzCoordTransformDesc* desc)
{
    ANN(desc);
    DvzCoordTransformDesc out = *desc;
    if (out.kind == DVZ_COORD_TRANSFORM_POLAR &&
        out.params[DVZ_COORD_POLAR_THETA_DIRECTION] == 0.0)
        out.params[DVZ_COORD_POLAR_THETA_DIRECTION] = 1.0;
    return out;
}



void _coord_projection_forward(const DvzCoordProjection* proj, const double in[2], double out[2])
{
    ANN(proj);
    ANN(in);
    ANN(out);
    if (proj->kind != DVZ_COORD_TRANSFORM_POLAR)
    {
        const double x = in[0], y = in[1];
        out[0] = x;
        out[1] = y;
        return;
    }
    const double theta = in[0];
    const double rho = in[1] - proj->rho0;
    if (!isfinite(theta) || !isfinite(rho) || fabs(theta) > DVZ_COORD_POLAR_THETA_MAX ||
        !(rho >= 0.0))
    {
        out[0] = NAN;
        out[1] = NAN;
        return;
    }
    out[0] = rho * cos(theta);
    out[1] = rho * sin(theta);
}



void _coord_projection_inverse(
    const DvzCoordProjection* proj, double theta_min, double pole_rho, const double in[2],
    double out[2])
{
    ANN(proj);
    ANN(in);
    ANN(out);
    if (proj->kind != DVZ_COORD_TRANSFORM_POLAR)
    {
        const double x = in[0], y = in[1];
        out[0] = x;
        out[1] = y;
        return;
    }
    const double u = in[0], v = in[1];
    const double rho = hypot(u, v);
    if (!isfinite(rho))
    {
        out[0] = NAN;
        out[1] = NAN;
        return;
    }
    double theta = 0.0;
    if (rho <= pole_rho)
    {
        // The pole reads as (theta_min, r_origin).
        out[0] = isfinite(theta_min) ? theta_min : 0.0;
        out[1] = proj->rho0;
        return;
    }
    theta = atan2(v, u);
    if (isfinite(theta_min))
    {
        double d = theta - theta_min;
        d -= COORD_TWO_PI * floor(d / COORD_TWO_PI);
        if (d >= COORD_TWO_PI)
            d -= COORD_TWO_PI;
        theta = theta_min + d;
    }
    out[0] = theta;
    out[1] = rho + proj->rho0;
}



/*************************************************************************************************/
/*  Panel slot                                                                                   */
/*************************************************************************************************/

bool _panel_projected(const DvzPanel* panel)
{
    return panel != NULL && panel->coord_transform.kind != DVZ_COORD_TRANSFORM_NONE;
}



/**
 * Return the scaled radius of r_origin for a panel and a candidate descriptor.
 */
static double _panel_polar_rho0(const DvzPanel* panel, const DvzCoordTransformDesc* desc)
{
    const double origin = desc->params[DVZ_COORD_POLAR_R_ORIGIN];
    if (!isnan(origin))
        return _panel_scale_forward(panel, DVZ_DIM_Y, origin);
    DvzDataDomain dx = {0}, dy = {0};
    if (!_scene_panel_source_domains(panel, &dx, &dy))
        return NAN;
    double lo = 0.0, hi = 0.0;
    _panel_scale_domain(panel, DVZ_DIM_Y, dy.min, dy.max, &lo, &hi);
    return fmin(lo, hi);
}



bool _panel_projection_resolve(const DvzPanel* panel, DvzCoordProjection* out)
{
    ANN(out);
    *out = (DvzCoordProjection){.kind = DVZ_COORD_TRANSFORM_NONE};
    if (!_panel_projected(panel))
        return true;
    out->kind = panel->coord_transform.kind;
    out->rho0 = _panel_polar_rho0(panel, &panel->coord_transform);
    return isfinite(out->rho0);
}



uint32_t _coord_projection_extreme_points(
    const DvzCoordProjection* proj, double theta_offset, double theta_direction,
    const double scaled_x[2], const double scaled_y[2], double out[DVZ_COORD_EXTREME_POINTS][2])
{
    ANN(proj);
    ANN(out);
    if (proj->kind != DVZ_COORD_TRANSFORM_POLAR)
        return 0;
    const double ta = fmin(scaled_x[0], scaled_x[1]);
    const double tb = fmax(scaled_x[0], scaled_x[1]);
    const double rho_a = fmax(0.0, fmin(scaled_y[0], scaled_y[1]) - proj->rho0);
    const double rho_b = fmax(scaled_y[0], scaled_y[1]) - proj->rho0;
    const double dir = theta_direction < 0.0 ? -1.0 : 1.0;
    if (!isfinite(ta) || !isfinite(tb) || !isfinite(rho_a) || !isfinite(rho_b) || !(rho_b > 0.0) ||
        fabs(ta) > DVZ_COORD_POLAR_THETA_MAX || fabs(tb) > DVZ_COORD_POLAR_THETA_MAX ||
        !isfinite(theta_offset))
        return 0;
    uint32_t n = 0;
    const bool full = tb - ta >= COORD_FULL_TURN;
    if (!full)
    {
        const double thetas[2] = {ta, tb};
        const double rhos[2] = {rho_a, rho_b};
        for (uint32_t i = 0; i < 2; i++)
            for (uint32_t j = 0; j < 2; j++)
            {
                out[n][0] = rhos[j] * cos(thetas[i]);
                out[n][1] = rhos[j] * sin(thetas[i]);
                n++;
            }
    }
    // Outer-arc points where the rotated angle phi = offset + dir * theta crosses an axis.
    double phi_a = theta_offset + dir * ta;
    double phi_b = theta_offset + dir * tb;
    if (phi_b < phi_a)
    {
        const double t = phi_a;
        phi_a = phi_b;
        phi_b = t;
    }
    if (full)
        phi_b = phi_a + COORD_TWO_PI;
    const double k0 = ceil(phi_a / COORD_HALF_PI);
    const double k1 = floor(phi_b / COORD_HALF_PI);
    for (double k = k0; k <= k1 && n < DVZ_COORD_EXTREME_POINTS; k += 1.0)
    {
        const double theta = (k * COORD_HALF_PI - theta_offset) * dir;
        out[n][0] = rho_b * cos(theta);
        out[n][1] = rho_b * sin(theta);
        n++;
    }
    return n;
}



bool _panel_projected_fit(
    const DvzPanel* panel, const double scaled_x[2], const double scaled_y[2],
    DvzCoordProjectedFit* out)
{
    ANN(panel);
    ANN(scaled_x);
    ANN(scaled_y);
    ANN(out);
    DvzCoordProjection proj = {0};
    if (!_panel_projected(panel) || !_panel_projection_resolve(panel, &proj))
        return false;
    // Reversed angle or radius domains are refused on projected panels (v1).
    if (!(scaled_x[1] > scaled_x[0]) || !(scaled_y[1] > scaled_y[0]))
        return false;
    const DvzCoordTransformDesc* desc = &panel->coord_transform;
    out->theta_offset = desc->params[DVZ_COORD_POLAR_THETA_OFFSET];
    out->theta_direction = desc->params[DVZ_COORD_POLAR_THETA_DIRECTION] < 0.0 ? -1.0 : 1.0;
    out->theta_min = scaled_x[0];
    out->rho_max = scaled_y[1] - proj.rho0;

    double points[DVZ_COORD_EXTREME_POINTS][2];
    const uint32_t n = _coord_projection_extreme_points(
        &proj, out->theta_offset, out->theta_direction, scaled_x, scaled_y, points);
    if (n == 0)
        return false;
    // Bounding box after the rotation and mirror of the affine fit.
    const double c = cos(out->theta_offset), sn = sin(out->theta_offset);
    double* box = out->box;
    box[0] = box[2] = INFINITY;
    box[1] = box[3] = -INFINITY;
    for (uint32_t i = 0; i < n; i++)
    {
        const double u = points[i][0], v = out->theta_direction * points[i][1];
        const double x = c * u - sn * v, y = sn * u + c * v;
        box[0] = fmin(box[0], x);
        box[1] = fmax(box[1], x);
        box[2] = fmin(box[2], y);
        box[3] = fmax(box[3], y);
    }
    return box[1] > box[0] && box[3] > box[2];
}



bool _panel_polar_fit_box(const DvzPanel* panel, double box[4])
{
    ANN(box);
    if (panel == NULL || panel->coord_transform.kind != DVZ_COORD_TRANSFORM_POLAR)
        return false;
    DvzDataDomain dx = {0}, dy = {0};
    if (!_scene_panel_source_domains(panel, &dx, &dy))
        return false;
    double sx[2] = {0}, sy[2] = {0};
    _panel_scale_domain(panel, DVZ_DIM_X, dx.min, dx.max, &sx[0], &sx[1]);
    _panel_scale_domain(panel, DVZ_DIM_Y, dy.min, dy.max, &sy[0], &sy[1]);
    DvzCoordProjectedFit fit = {0};
    if (!_panel_projected_fit(panel, sx, sy, &fit))
        return false;
    memcpy(box, fit.box, sizeof(fit.box));
    return true;
}



bool _panel_polar_box_aspect(const DvzPanel* panel, float* out_aspect)
{
    ANN(out_aspect);
    *out_aspect = 0.0f;
    if (panel == NULL || panel->coord_transform.kind != DVZ_COORD_TRANSFORM_POLAR)
        return false;
    DvzDataDomain dx = {0}, dy = {0};
    if (!_scene_panel_source_domains(panel, &dx, &dy))
        return false;
    double sx[2] = {0}, sy[2] = {0};
    _panel_scale_domain(panel, DVZ_DIM_X, dx.min, dx.max, &sx[0], &sx[1]);
    _panel_scale_domain(panel, DVZ_DIM_Y, dy.min, dy.max, &sy[0], &sy[1]);
    DvzCoordProjectedFit fit = {0};
    if (panel->polar_fit_frozen)
        memcpy(fit.box, panel->polar_frozen_box, sizeof(fit.box));
    else if (!_panel_projected_fit(panel, sx, sy, &fit))
        return false;
    double w = fit.box[1] - fit.box[0];
    double h = fit.box[3] - fit.box[2];
    if (panel->view2d_enabled)
    {
        // The view adds the same padding on both axes (a fraction of the larger span).
        const double pad = 2.0 * (double)panel->view2d.padding * fmax(w, h);
        w += pad;
        h += pad;
    }
    const double aspect = w / h;
    if (!isfinite(aspect) || !(aspect > 0.0))
        return false;
    *out_aspect = (float)aspect;
    return true;
}



/* Rotations sampled by the polar bucket bound, and its margin for rotations between samples. */
#define DVZ_POLAR_BUCKET_ROTATIONS 256u
#define DVZ_POLAR_BUCKET_MARGIN    1.05



/*
 * Rotation-invariant upper bound of the pixels per projected unit of a polar panel (XA3).
 *
 * The fit of a sector depends on its rotated bounding box, and the plot rectangle on the guide
 * reserve, so the exact ppu moves with theta_offset and theta_direction. The bound takes the
 * panel rectangle (which contains the plot rectangle) and the largest fit over a fixed set of
 * absolute rotations, which the mirror maps onto itself: rotating or mirroring the plot never
 * changes the bucket, and the bound is at least the exact ppu, so the tessellation stays within
 * its pixel tolerance. A full circle overestimates by the reserve fraction only. Panning changes
 * neither the zoom factors nor the fit, so it never changes the bucket either.
 */
static bool _panel_polar_bucket_ppu(
    const DvzPanel* panel, const DvzPanelView2DResolved* resolved, const float extent[4],
    double device, double* out)
{
    if (panel->coord_transform.kind != DVZ_COORD_TRANSFORM_POLAR || panel->figure == NULL)
        return false;
    DvzCoordProjection proj = {0};
    if (!_panel_projection_resolve(panel, &proj))
        return false;
    float pw = 0.0f, ph = 0.0f;
    _scene_panel_pixel_size(panel, &pw, &ph);
    const double ex = (double)extent[1] - (double)extent[0];
    const double ey = (double)extent[3] - (double)extent[2];
    const double zx = ((double)resolved->view_extent[1] - (double)resolved->view_extent[0]) / ex;
    const double zy = ((double)resolved->view_extent[3] - (double)resolved->view_extent[2]) / ey;
    // The larger zoom factor: an anisotropic programmatic zoom stretches the projected plane
    // most along that axis, and the bound must hold in the worst direction (PA6). It equals
    // the geometric mean under the isotropic zoom of the polar gestures.
    const double zoom = fmax(fabs(zx), fabs(zy));
    if (!(pw > 0.0f) || !(ph > 0.0f) || !isfinite(zoom) || !(zoom > 0.0))
        return false;
    double best = 0.0;
    for (uint32_t k = 0; k < DVZ_POLAR_BUCKET_ROTATIONS; k++)
    {
        const double phi = 2.0 * M_PI * (double)k / (double)DVZ_POLAR_BUCKET_ROTATIONS;
        double points[DVZ_COORD_EXTREME_POINTS][2];
        const uint32_t n = _coord_projection_extreme_points(
            &proj, phi, 1.0, resolved->scaled_x, resolved->scaled_y, points);
        if (n == 0)
            return false;
        const double c = cos(phi), s = sin(phi);
        double box[4] = {INFINITY, -INFINITY, INFINITY, -INFINITY};
        for (uint32_t i = 0; i < n; i++)
        {
            const double x = c * points[i][0] - s * points[i][1];
            const double y = s * points[i][0] + c * points[i][1];
            box[0] = fmin(box[0], x);
            box[1] = fmax(box[1], x);
            box[2] = fmin(box[2], y);
            box[3] = fmax(box[3], y);
        }
        const double bw = box[1] - box[0], bh = box[3] - box[2];
        if (!(bw > 0.0) || !(bh > 0.0))
            return false;
        best = fmax(best, fmin((double)pw / bw, (double)ph / bh));
    }
    *out = DVZ_POLAR_BUCKET_MARGIN * device * zoom * best;
    return isfinite(*out) && *out > 0.0;
}



bool _panel_coord_bucket(const DvzPanel* panel, int32_t* out_bucket, double* out_ppu)
{
    ANN(out_bucket);
    *out_bucket = INT32_MIN;
    if (!_panel_projected(panel))
        return false;
    DvzPanelView2DResolved resolved = {0};
    DvzRect plot = {0};
    float extent[4] = {0};
    if (!_scene_panel_view2d_resolve(panel, &resolved) || !dvz_panel_plot_rect_px(panel, &plot) ||
        !_scene_panel_panzoom_extent(panel, extent))
        return false;
    const double ew = (double)extent[1] - (double)extent[0];
    const double eh = (double)extent[3] - (double)extent[2];
    if (!(fabs(ew) > 0.0) || !(fabs(eh) > 0.0) || !(plot.width > 0.0f) || !(plot.height > 0.0f))
        return false;
    double device = 1.0;
    if (panel->figure != NULL)
        device = 0.5 *
                 ((double)_scene_scale_or_one(panel->figure->device_scale_x) +
                  (double)_scene_scale_or_one(panel->figure->device_scale_y)) *
                 (double)_scene_scale_or_one(panel->figure->render_scale);
    // Device pixels per VIEW unit, then the largest singular value of the projected-plane to
    // pixel map: the worst direction bounds the screen error.
    const double kx = (double)plot.width * device / fabs(ew);
    const double ky = (double)plot.height * device / fabs(eh);
    const double a = kx * (double)resolved.data_to_view[0][0];
    const double b = kx * (double)resolved.data_to_view[1][0];
    const double c = ky * (double)resolved.data_to_view[0][1];
    const double d = ky * (double)resolved.data_to_view[1][1];
    double ppu = 0.5 * (hypot(a + d, c - b) + hypot(a - d, b + c));
    double ppu_polar = 0.0;
    if (_panel_polar_bucket_ppu(panel, &resolved, extent, device, &ppu_polar))
        ppu = ppu_polar;
    if (!isfinite(ppu) || !(ppu > 0.0))
        return false;
    const double lg = floor(log2(ppu));
    if (!(lg > -1000.0) || !(lg < 1000.0))
        return false;
    *out_bucket = (int32_t)lg;
    if (out_ppu != NULL)
        *out_ppu = ppu;
    return true;
}



bool _attach_coord_tessellates(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    return _panel_projected(panel) && attach != NULL &&
           attach->coord_space == DVZ_VISUAL_COORD_DATA &&
           attach->interpolation == DVZ_COORD_INTERPOLATION_DATA && attach->visual != NULL &&
           attach->visual->ops != NULL &&
           attach->visual->ops->coord_edges == DVZ_COORD_EDGES_TESSELLATED;
}



void _attach_coord_chain(const DvzPanel* panel, const DvzPanelAttach* attach, DvzCoordChain* out)
{
    ANN(out);
    const DvzAxisScaleDesc linear = dvz_axis_scale_desc();
    const DvzAxisScaleDesc* sx = _attach_axis_scale(panel, attach, DVZ_DIM_X);
    const DvzAxisScaleDesc* sy = _attach_axis_scale(panel, attach, DVZ_DIM_Y);
    out->scales[0] = sx != NULL ? *sx : linear;
    out->scales[1] = sy != NULL ? *sy : linear;
    out->projection = (DvzCoordProjection){.kind = DVZ_COORD_TRANSFORM_NONE};
    if (_attach_binding_resolved(panel, attach) && _panel_projected(panel) &&
        !_panel_projection_resolve(panel, &out->projection))
    {
        // An unresolvable projection hides every point instead of drawing them unprojected.
        out->projection.rho0 = NAN;
    }
    out->tessellate = false;
    out->bucket = INT32_MIN;
    out->px_per_unit = 0.0;
    out->max_buffer_size = panel != NULL && panel->figure != NULL
                               ? panel->figure->emit_max_buffer_size
                               : 0;
    if (_attach_binding_resolved(panel, attach) && _attach_coord_tessellates(panel, attach) &&
        _panel_coord_bucket(panel, &out->bucket, NULL))
    {
        out->tessellate = true;
        out->px_per_unit = ldexp(1.0, out->bucket + 1);
    }
}



void _coord_chain_forward(const DvzCoordChain* chain, const double in[2], double out[2])
{
    ANN(chain);
    const double s[2] = {
        _axis_scale_forward(&chain->scales[0], in[0]),
        _axis_scale_forward(&chain->scales[1], in[1]),
    };
    _coord_projection_forward(&chain->projection, s, out);
}



uint64_t _coord_projection_signature(uint64_t scale_signature, const DvzCoordProjection* proj)
{
    ANN(proj);
    if (proj->kind == DVZ_COORD_TRANSFORM_NONE)
        return scale_signature;
    uint64_t h = UINT64_C(1469598103934665603);
    const uint32_t tag = 0xC00Du;
    h = _coord_hash(h, &tag, sizeof(tag));
    h = _coord_hash(h, &scale_signature, sizeof(scale_signature));
    const uint32_t kind = (uint32_t)proj->kind;
    h = _coord_hash(h, &kind, sizeof(kind));
    // NaN rho0 (unresolvable) hashes as one canonical value.
    const double rho0 = isnan(proj->rho0) ? NAN : proj->rho0 + 0.0;
    h = _coord_hash(h, &rho0, sizeof(rho0));
    return h != 0 ? h : 1;
}



uint64_t _panel_coord_signature(const DvzPanel* panel)
{
    const uint64_t scales = _panel_axis_scale_signature(panel);
    if (!_panel_projected(panel))
        return scales;
    DvzCoordProjection proj = {0};
    if (!_panel_projection_resolve(panel, &proj))
        proj.rho0 = NAN;
    return _coord_projection_signature(scales, &proj);
}



static bool _polar_origin_valid(
    const DvzCoordTransformDesc* desc, const DvzAxisScaleDesc* scale_r, double r_max);



bool _panel_coord_domain_valid(const DvzPanel* panel, DvzDim dim, double min, double max)
{
    if (!_panel_projected(panel))
        return true;
    if (!(max > min))
    {
        log_error("coord.projection.domain_reversed: a projected panel needs increasing domains");
        return false;
    }
    if (dim == DVZ_DIM_X &&
        (fabs(min) > DVZ_COORD_POLAR_THETA_MAX || fabs(max) > DVZ_COORD_POLAR_THETA_MAX))
    {
        log_error("coord.projection.domain_invalid: the angle domain must stay within 1e6 rad");
        return false;
    }
    if (dim == DVZ_DIM_Y &&
        !_polar_origin_valid(&panel->coord_transform, _panel_axis_scale(panel, DVZ_DIM_Y), max))
        return false;
    return true;
}



static bool
_polar_scale_valid(const DvzCoordTransformDesc* desc, DvzDim dim, const DvzAxisScaleDesc* scale)
{
    if (scale == NULL || scale->kind == DVZ_AXIS_SCALE_LINEAR)
        return true;
    if (dim == DVZ_DIM_X)
    {
        log_error("coord.projection.angle_scale: a polar angle scale must be linear");
        return false;
    }
    const double origin = desc->params[DVZ_COORD_POLAR_R_ORIGIN];
    if (scale->kind == DVZ_AXIS_SCALE_LOG && !isnan(origin) && !(origin > 0.0))
    {
        log_error("coord.projection.r_origin: a log radius needs a positive r_origin");
        return false;
    }
    return true;
}



/*
 * Whether an explicit r_origin leaves a drawable radius range (XA9): the scaled radius maximum
 * must lie above the scaled r_origin, otherwise every point is hidden and the fit has no extent.
 */
static bool _polar_origin_valid(
    const DvzCoordTransformDesc* desc, const DvzAxisScaleDesc* scale_r, double r_max)
{
    const double origin = desc->params[DVZ_COORD_POLAR_R_ORIGIN];
    if (desc->kind != DVZ_COORD_TRANSFORM_POLAR || isnan(origin))
        return true;
    DvzAxisScaleDesc linear = dvz_axis_scale_desc();
    const DvzAxisScaleDesc* s = scale_r != NULL ? scale_r : &linear;
    const double rho0 = _axis_scale_forward(s, origin);
    const double top = _axis_scale_forward(s, r_max);
    if (isfinite(rho0) && isfinite(top) && top > rho0)
        return true;
    log_error(
        "coord.projection.r_origin: r_origin %g must lie below the radius-domain maximum %g",
        origin, r_max);
    return false;
}



bool _panel_coord_scale_valid(const DvzPanel* panel, DvzDim dim, const DvzAxisScaleDesc* scale)
{
    if (!_panel_projected(panel))
        return true;
    if (!_polar_scale_valid(&panel->coord_transform, dim, scale))
        return false;
    DvzDataDomain dx = {0}, dy = {0};
    if (dim == DVZ_DIM_Y && _scene_panel_source_domains(panel, &dx, &dy))
        return _polar_origin_valid(&panel->coord_transform, scale, dy.max);
    return true;
}



/*************************************************************************************************/
/*  Cartesian axes while projected (A-7)                                                         */
/*************************************************************************************************/

static void _panel_coord_hide_axes(DvzPanel* panel)
{
    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxis* axis = &panel->axes[d];
        panel->coord_axes_saved[d] = axis->panel == panel && axis->enabled;
        if (!panel->coord_axes_saved[d])
            continue;
        axis->enabled = false;
        _axis_hide_guides(axis);
        _axis_hide_text(axis);
        _axis_mark_dirty(axis);
    }
}



static void _panel_coord_restore_axes(DvzPanel* panel)
{
    for (uint32_t d = 0; d < 2; d++)
    {
        DvzAxis* axis = &panel->axes[d];
        if (panel->coord_axes_saved[d] && axis->panel == panel)
        {
            axis->enabled = true;
            _axis_mark_dirty(axis);
        }
        panel->coord_axes_saved[d] = false;
    }
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzCoordTransformDesc dvz_coord_transform_desc(void)
{
    DvzCoordTransformDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzCoordTransformDesc),
        .kind = DVZ_COORD_TRANSFORM_NONE,
    };
    desc.params[DVZ_COORD_POLAR_R_ORIGIN] = NAN;
    return desc;
}



DvzResult dvz_panel_set_coord_transform(DvzPanel* panel, const DvzCoordTransformDesc* desc)
{
    if (panel == NULL)
        return DVZ_ERROR;
    if (desc != NULL && !_coord_transform_desc_valid(desc, true))
        return DVZ_ERROR;

    if (desc == NULL || desc->kind == DVZ_COORD_TRANSFORM_NONE)
    {
        if (!_panel_projected(panel))
            return DVZ_OK;
        memset(&panel->coord_transform, 0, sizeof(panel->coord_transform));
        // A rotation drag in progress loses its frozen fit with the projection.
        panel->polar_fit_frozen = false;
        _panel_coord_restore_axes(panel);
        _scene_panel_view_dirty(panel);
        _panel_mark_layout_changed(panel);
        _scene_notify_request_frame(panel->figure);
        return DVZ_OK;
    }

    DvzCoordTransformDesc canonical = _coord_transform_canonical(desc);
    if (panel->camera != NULL || panel->has_data_box3d || panel->axes3d != NULL)
    {
        log_error("coord.projection.panel_3d: a coordinate projection needs a 2D panel");
        return DVZ_ERROR;
    }
    if (_panel_has_controller_links(panel))
    {
        log_error(
            "coord.projection.linked: a projected panel cannot share a controller link (v1)");
        return DVZ_ERROR;
    }
    // ARCH-AXES-2 v1: twin and secondary axes (and the domain-1 bindings that need a twin) are
    // 2D-only, so a panel with extra axes refuses a projection; extra axes are never removed.
    if (_scene_panel_refuse_projection(panel, "a coordinate projection"))
        return DVZ_ERROR;
    for (uint32_t d = 0; d < 2; d++)
    {
        if (!_polar_scale_valid(&canonical, (DvzDim)d, _panel_axis_scale(panel, (DvzDim)d)))
            return DVZ_ERROR;
    }
    DvzDataDomain dx = {0}, dy = {0};
    if (!_scene_panel_source_domains(panel, &dx, &dy))
        return DVZ_ERROR;
    if (!(dx.max > dx.min) || !(dy.max > dy.min))
    {
        log_error("coord.projection.domain_reversed: a projected panel needs increasing domains");
        return DVZ_ERROR;
    }
    if (fabs(dx.min) > DVZ_COORD_POLAR_THETA_MAX || fabs(dx.max) > DVZ_COORD_POLAR_THETA_MAX)
    {
        log_error("coord.projection.domain_invalid: the angle domain must stay within 1e6 rad");
        return DVZ_ERROR;
    }
    if (!_polar_origin_valid(&canonical, _panel_axis_scale(panel, DVZ_DIM_Y), dy.max))
        return DVZ_ERROR;

    const bool was_projected = _panel_projected(panel);
    if (was_projected && memcmp(&panel->coord_transform, &canonical, sizeof(canonical)) == 0)
        return DVZ_OK;
    panel->coord_transform = canonical;
    if (!was_projected)
        _panel_coord_hide_axes(panel);
    _scene_panel_view_dirty(panel);
    _panel_mark_layout_changed(panel);
    _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



bool dvz_panel_coord_transform(const DvzPanel* panel, DvzCoordTransformDesc* out)
{
    if (panel == NULL || out == NULL)
        return false;
    if (!_panel_projected(panel))
    {
        *out = dvz_coord_transform_desc();
        return false;
    }
    *out = panel->coord_transform;
    return true;
}



/**
 * Return the standalone projection of a descriptor (NaN r_origin read as 0).
 */
static DvzCoordProjection _desc_projection(const DvzCoordTransformDesc* desc)
{
    DvzCoordProjection proj = {.kind = desc->kind};
    if (desc->kind == DVZ_COORD_TRANSFORM_POLAR)
    {
        const double origin = desc->params[DVZ_COORD_POLAR_R_ORIGIN];
        proj.rho0 = isnan(origin) ? 0.0 : origin;
    }
    return proj;
}



DvzResult dvz_coord_transform_forward(
    const DvzCoordTransformDesc* desc, uint64_t count, const double* in_xy, double* out_xy)
{
    if (!_coord_transform_desc_valid(desc, true))
        return DVZ_ERROR;
    if (count > 0 && (in_xy == NULL || out_xy == NULL))
    {
        log_error("dvz_coord_transform_forward: NULL point arrays");
        return DVZ_ERROR;
    }
    const DvzCoordProjection proj = _desc_projection(desc);
    for (uint64_t i = 0; i < count; i++)
    {
        const double p[2] = {in_xy[2 * i], in_xy[2 * i + 1]};
        _coord_projection_forward(&proj, p, &out_xy[2 * i]);
    }
    return DVZ_OK;
}



DvzResult dvz_coord_transform_inverse(
    const DvzCoordTransformDesc* desc, uint64_t count, const double* in_xy, double* out_xy)
{
    if (!_coord_transform_desc_valid(desc, true))
        return DVZ_ERROR;
    if (count > 0 && (in_xy == NULL || out_xy == NULL))
    {
        log_error("dvz_coord_transform_inverse: NULL point arrays");
        return DVZ_ERROR;
    }
    const DvzCoordProjection proj = _desc_projection(desc);
    for (uint64_t i = 0; i < count; i++)
    {
        const double p[2] = {in_xy[2 * i], in_xy[2 * i + 1]};
        _coord_projection_inverse(&proj, NAN, 0.0, p, &out_xy[2 * i]);
    }
    return DVZ_OK;
}
