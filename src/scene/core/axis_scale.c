/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Per-axis panel scales                                                                        */
/*************************************************************************************************/

/*
 * One float64 forward/inverse pair per axis scale, used by Stage A position derivation, the
 * panel view fit, coordinate queries, ticks and bounds (contract C-SCALE):
 *
 *     DATA -(f per axis)-> scaled -(affine data_to_view)-> VIEW -(pan/zoom)-> clip
 *
 * Log: f(x) = log10(x) for every base; x <= 0 maps to -1000 * log10(base) (clip, Matplotlib's
 * -1000 in log-base units) or NaN (mask). Symlog: Matplotlib's SymmetricalLogTransform.
 */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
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
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_AXIS_SCALE_DESC_KNOWN_FLAGS 0u

// Matplotlib's default symlog threshold (SymmetricalLogScale linthresh=2).
#define DVZ_AXIS_SCALE_DEFAULT_LINTHRESH 2.0



/*************************************************************************************************/
/*  Scale math                                                                                   */
/*************************************************************************************************/

/**
 * Return whether a scale descriptor is the identity.
 *
 * @param scale the scale, or NULL for linear
 * @return whether the scale is linear
 */
bool _axis_scale_is_linear(const DvzAxisScaleDesc* scale)
{
    return scale == NULL || scale->kind == DVZ_AXIS_SCALE_LINEAR;
}



/**
 * Return Matplotlib's symlog linear-region slope `linscale / (1 - 1/base)`.
 *
 * @param scale a symlog scale
 * @return the slope
 */
double _axis_scale_symlog_slope(const DvzAxisScaleDesc* scale)
{
    ANN(scale);
    return scale->linscale / (1.0 - 1.0 / scale->base);
}



/**
 * Return the scaled value of `x <= 0` on a clipping log axis, in log10 units.
 *
 * @param scale a log scale
 * @return -1000 * log10(base)
 */
double _axis_scale_log_clip_value(const DvzAxisScaleDesc* scale)
{
    ANN(scale);
    return -DVZ_AXIS_SCALE_CLIP_DECADES * log10(scale->base);
}



/**
 * Map one DATA value to its scaled value.
 *
 * Non-finite inputs stay non-finite (source-invalid rows stay invalid). Masked log values map to
 * NaN.
 *
 * @param scale the scale, or NULL for linear
 * @param x DATA value
 * @return scaled value
 */
double _axis_scale_forward(const DvzAxisScaleDesc* scale, double x)
{
    if (_axis_scale_is_linear(scale) || isnan(x))
        return x;
    if (scale->kind == DVZ_AXIS_SCALE_LOG)
    {
        if (x > 0.0)
            return log10(x);
        if (isinf(x))
            return NAN;
        if (scale->nonpositive == DVZ_AXIS_SCALE_NONPOSITIVE_MASK)
            return NAN;
        return _axis_scale_log_clip_value(scale);
    }
    // Symlog (Matplotlib 3.11 SymmetricalLogTransform.transform_non_affine).
    if (!isfinite(x))
        return x;
    const double a = _axis_scale_symlog_slope(scale);
    const double thresh = scale->linthresh;
    const double ax = fabs(x);
    if (ax <= thresh)
        return x * a;
    const double y = thresh * (a + log(ax / thresh) / log(scale->base));
    return x < 0.0 ? -y : y;
}



/**
 * Map one scaled value back to its DATA value.
 *
 * @param scale the scale, or NULL for linear
 * @param y scaled value
 * @return DATA value
 */
double _axis_scale_inverse(const DvzAxisScaleDesc* scale, double y)
{
    if (_axis_scale_is_linear(scale) || isnan(y))
        return y;
    if (scale->kind == DVZ_AXIS_SCALE_LOG)
        return pow(10.0, y);
    // Symlog (Matplotlib 3.11 InvertedSymmetricalLogTransform).
    const double a = _axis_scale_symlog_slope(scale);
    const double thresh = scale->linthresh;
    const double ay = fabs(y);
    if (ay <= thresh * a)
        return y / a;
    const double x = thresh * pow(scale->base, ay / thresh - a);
    return y < 0.0 ? -x : x;
}



/**
 * Transform X and Y of a float32 vec3 array through two axis scales in float64.
 *
 * @param sx X scale, or NULL for linear
 * @param sy Y scale, or NULL for linear
 * @param src source rows
 * @param dst destination rows, may alias src
 * @param count row count
 */
void _axis_scale_transform_vec3(
    const DvzAxisScaleDesc* sx, const DvzAxisScaleDesc* sy, const float* src, float* dst,
    uint64_t count)
{
    ANN(src);
    ANN(dst);
    const bool lx = _axis_scale_is_linear(sx);
    const bool ly = _axis_scale_is_linear(sy);
    for (uint64_t i = 0; i < count; i++)
    {
        const float x = src[3 * i + 0];
        const float y = src[3 * i + 1];
        const float z = src[3 * i + 2];
        dst[3 * i + 0] = lx ? x : (float)_axis_scale_forward(sx, (double)x);
        dst[3 * i + 1] = ly ? y : (float)_axis_scale_forward(sy, (double)y);
        dst[3 * i + 2] = z;
    }
}



/*************************************************************************************************/
/*  Validation                                                                                   */
/*************************************************************************************************/

/**
 * Validate a public axis scale descriptor.
 *
 * Fields that do not apply to the kind are not checked.
 *
 * @param desc the descriptor
 * @return whether it is valid
 */
static bool _axis_scale_desc_validate(const DvzAxisScaleDesc* desc)
{
    if (!DVZ_STRUCT_VALID(desc, DvzAxisScaleDesc, DVZ_AXIS_SCALE_DESC_KNOWN_FLAGS))
    {
        log_error("invalid axis scale descriptor ABI");
        return false;
    }
    switch (desc->kind)
    {
    case DVZ_AXIS_SCALE_LINEAR:
        return true;
    case DVZ_AXIS_SCALE_LOG:
    case DVZ_AXIS_SCALE_SYMLOG:
        break;
    default:
        log_error("unknown axis scale kind %d", (int)desc->kind);
        return false;
    }
    if (!isfinite(desc->base) || !(desc->base > 1.0))
    {
        log_error("axis scale base must be a finite value above 1");
        return false;
    }
    if (desc->kind == DVZ_AXIS_SCALE_LOG && desc->nonpositive != DVZ_AXIS_SCALE_NONPOSITIVE_CLIP &&
        desc->nonpositive != DVZ_AXIS_SCALE_NONPOSITIVE_MASK)
    {
        log_error("unknown axis scale nonpositive policy %d", (int)desc->nonpositive);
        return false;
    }
    if (desc->kind == DVZ_AXIS_SCALE_SYMLOG &&
        (!isfinite(desc->linthresh) || !(desc->linthresh > 0.0) || !isfinite(desc->linscale) ||
         !(desc->linscale > 0.0)))
    {
        log_error("symlog linthresh and linscale must be finite positive values");
        return false;
    }
    return true;
}



/**
 * Return the canonical form of a valid descriptor: fields unused by its kind get defaults.
 *
 * Two descriptors with the same function compare equal and share one signature.
 *
 * @param desc a valid descriptor
 * @return the canonical descriptor
 */
static DvzAxisScaleDesc _axis_scale_canonical(const DvzAxisScaleDesc* desc)
{
    ANN(desc);
    DvzAxisScaleDesc out = dvz_axis_scale_desc();
    out.kind = desc->kind;
    if (desc->kind == DVZ_AXIS_SCALE_LOG)
    {
        out.base = desc->base;
        out.nonpositive = desc->nonpositive;
    }
    else if (desc->kind == DVZ_AXIS_SCALE_SYMLOG)
    {
        out.base = desc->base;
        out.linthresh = desc->linthresh;
        out.linscale = desc->linscale;
    }
    return out;
}



/**
 * Return whether two canonical descriptors describe the same function.
 *
 * @param a first descriptor
 * @param b second descriptor
 * @return whether they are equal
 */
static bool _axis_scale_equal(const DvzAxisScaleDesc* a, const DvzAxisScaleDesc* b)
{
    ANN(a);
    ANN(b);
    if (_axis_scale_is_linear(a) || _axis_scale_is_linear(b))
        return _axis_scale_is_linear(a) && _axis_scale_is_linear(b);
    return a->kind == b->kind && a->base == b->base && a->linthresh == b->linthresh &&
           a->linscale == b->linscale && a->nonpositive == b->nonpositive;
}



/*************************************************************************************************/
/*  Panel helpers                                                                                */
/*************************************************************************************************/

/**
 * Return the nonlinear scale of one panel dimension.
 *
 * @param panel the panel
 * @param dim DVZ_DIM_X or DVZ_DIM_Y
 * @return the scale, or NULL when linear
 */
const DvzAxisScaleDesc* _panel_axis_scale(const DvzPanel* panel, DvzDim dim)
{
    if (panel == NULL || (dim != DVZ_DIM_X && dim != DVZ_DIM_Y))
        return NULL;
    const DvzAxisScaleDesc* scale = &panel->axis_scales[(uint32_t)dim];
    return _axis_scale_is_linear(scale) ? NULL : scale;
}




/**
 * Return the nonlinear scale of one domain of a panel dimension.
 *
 * @param panel the panel
 * @param dim DVZ_DIM_X or DVZ_DIM_Y
 * @param index domain index: 0 primary, 1 twin
 * @return the scale, or NULL when linear or when the domain does not exist
 */
const DvzAxisScaleDesc* _panel_axis_scale_at(const DvzPanel* panel, DvzDim dim, uint32_t index)
{
    if (index == 0)
        return _panel_axis_scale(panel, dim);
    if (!_scene_panel_domain_exists(panel, dim, index))
        return NULL;
    const DvzAxisScaleDesc* scale = &panel->twin_scales[(uint32_t)dim];
    return _axis_scale_is_linear(scale) ? NULL : scale;
}



/**
 * Return the nonlinear scale of the domain an axis draws: its own domain for primary and twin
 * axes, NULL (linear) for secondary axes, whose ticks come through their converter.
 *
 * @param axis the axis
 * @return the scale, or NULL
 */
const DvzAxisScaleDesc* _axis_domain_scale(const DvzAxis* axis)
{
    if (axis == NULL || axis->panel == NULL || axis->role == DVZ_AXIS_ROLE_SECONDARY)
        return NULL;
    return _panel_axis_scale_at(axis->panel, axis->dim, axis->domain_index);
}



/**
 * Return whether one panel has a nonlinear X or Y scale.
 *
 * @param panel the panel
 * @return whether a scale is set
 */
bool _panel_has_axis_scale(const DvzPanel* panel)
{
    return _panel_axis_scale(panel, DVZ_DIM_X) != NULL ||
           _panel_axis_scale(panel, DVZ_DIM_Y) != NULL;
}



/**
 * Mix bytes into an FNV-1a hash.
 *
 * @param h running hash
 * @param data bytes
 * @param size byte count
 * @return the new hash
 */
static uint64_t _axis_scale_hash(uint64_t h, const void* data, size_t size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    for (size_t i = 0; i < size; i++)
    {
        h ^= bytes[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}



/**
 * Return the 64-bit signature of an (X, Y) scale pair, 0 when both are linear.
 *
 * Only the fields that change `f` enter the signature (the stored scales are canonical).
 *
 * @param sx X scale, or NULL for linear
 * @param sy Y scale, or NULL for linear
 * @return the signature
 */
uint64_t _axis_scale_pair_signature(const DvzAxisScaleDesc* sx, const DvzAxisScaleDesc* sy)
{
    if (_axis_scale_is_linear(sx) && _axis_scale_is_linear(sy))
        return 0;
    uint64_t h = UINT64_C(1469598103934665603);
    const DvzAxisScaleDesc* scales[2] = {sx, sy};
    for (uint32_t d = 0; d < 2; d++)
    {
        const DvzAxisScaleDesc* scale = _axis_scale_is_linear(scales[d]) ? NULL : scales[d];
        uint32_t kind = scale != NULL ? (uint32_t)scale->kind : 0u;
        uint32_t nonpositive = scale != NULL ? (uint32_t)scale->nonpositive : 0u;
        double params[3] = {
            scale != NULL ? scale->base : 0.0,
            scale != NULL ? scale->linthresh : 0.0,
            scale != NULL ? scale->linscale : 0.0,
        };
        h = _axis_scale_hash(h, &kind, sizeof(kind));
        h = _axis_scale_hash(h, &nonpositive, sizeof(nonpositive));
        h = _axis_scale_hash(h, params, sizeof(params));
    }
    return h != 0 ? h : 1;
}



/**
 * Return the scale signature of one panel, 0 when both axes are linear.
 *
 * @param panel the panel
 * @return the signature
 */
uint64_t _panel_axis_scale_signature(const DvzPanel* panel)
{
    return _axis_scale_pair_signature(
        _panel_axis_scale(panel, DVZ_DIM_X), _panel_axis_scale(panel, DVZ_DIM_Y));
}






/*************************************************************************************************/
/*  Attachment coordinate chain                                                                  */
/*************************************************************************************************/

/**
 * Whether a panel contains a visual bound partly to its plot rectangle.
 *
 * @param panel the panel
 * @return true for an active mixed binding
 */
bool _scene_panel_has_mixed_geometry(const DvzPanel* panel)
{
    if (panel == NULL)
        return false;
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].fraction_axis != DVZ_PLOT_FRACTION_AXIS_NONE)
            return true;
    return false;
}



/**
 * Return whether an attachment's bound X and Y domains exist on its panel.
 *
 * Domain 0 always exists; domain 1 exists while the panel has a twin axis on that dimension.
 * dvz_panel_add_visual() refuses other bindings, so an unbound attachment only arises from
 * internal construction.
 *
 * @param panel the panel
 * @param attach the attachment
 * @return whether both bound domains resolve
 */
bool _attach_binding_resolved(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    return panel != NULL && attach != NULL &&
           _scene_panel_domain_exists(panel, DVZ_DIM_X, attach->domain_x) &&
           _scene_panel_domain_exists(panel, DVZ_DIM_Y, attach->domain_y);
}



/**
 * Return the scale of an attachment's bound domain on one dimension, or NULL for linear.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param dim the dimension
 * @return the nonlinear scale of the bound domain, or NULL (linear, non-2D or unbound)
 */
const DvzAxisScaleDesc*
_attach_axis_scale(const DvzPanel* panel, const DvzPanelAttach* attach, DvzDim dim)
{
    if (!_attach_binding_resolved(panel, attach))
        return NULL;
    if ((dim == DVZ_DIM_X && attach->fraction_axis == DVZ_PLOT_FRACTION_AXIS_X) ||
        (dim == DVZ_DIM_Y && attach->fraction_axis == DVZ_PLOT_FRACTION_AXIS_Y))
        return NULL;
    return _panel_axis_scale_at(panel, dim, dim == DVZ_DIM_X ? attach->domain_x : attach->domain_y);
}



/**
 * Return the coordinate signature of one attachment: 0 for an identity chain.
 *
 * The signature hashes the scales of the bound X and Y domains. An unresolved binding gets a
 * signature that never equals a resolved one, so it can never reuse another binding's variant.
 * A projected panel adds its resolved projection (ARCH-XFORM-1). Interpolation has no effect on
 * Cartesian panels and stays out, so CHORD and DATA attachments share variants there.
 *
 * @param panel the panel
 * @param attach the attachment
 * @return the signature
 */
uint64_t _attach_coord_signature(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    if (panel == NULL || attach == NULL)
        return 0;
    if (!_attach_binding_resolved(panel, attach))
    {
        const uint32_t ids[3] = {0xB17Du, attach->domain_x, attach->domain_y};
        uint64_t h = _axis_scale_hash(UINT64_C(1469598103934665603), ids, sizeof(ids));
        return h != 0 ? h : 1;
    }
    const uint64_t scales = _axis_scale_pair_signature(
        _attach_axis_scale(panel, attach, DVZ_DIM_X),
        _attach_axis_scale(panel, attach, DVZ_DIM_Y));
    if (!_panel_projected(panel))
        return scales;
    // A projected panel hashes its resolved projection too: r_origin and the radius scale change
    // the projected rows; theta offset and direction live in the affine fit and stay out.
    DvzCoordProjection proj = {0};
    if (!_panel_projection_resolve(panel, &proj))
        proj.rho0 = NAN;
    uint64_t h = _coord_projection_signature(scales, &proj);
    // Rule 4b: a tessellated (DATA-interpolated) attachment also keys on the zoom bucket, so a
    // bucket change rebuilds it; CHORD attachments and anchors keep one variant for all zooms.
    if (_attach_coord_tessellates(panel, attach))
    {
        int32_t bucket = INT32_MIN;
        (void)_panel_coord_bucket(panel, &bucket, NULL);
        const int32_t ids[2] = {(int32_t)0x7E55u, bucket};
        h = _axis_scale_hash(h, ids, sizeof(ids));
    }
    return h != 0 ? h : 1;
}



/**
 * Return whether an attachment needs the scale stage: a DATA attachment whose chain is not the
 * identity, or whose binding does not resolve (then it is not drawn).
 *
 * @param panel the panel
 * @param attach the attachment
 * @return whether the attachment draws derived geometry instead of its source
 */
bool _attach_scaled(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    return panel != NULL && attach != NULL && attach->coord_space == DVZ_VISUAL_COORD_DATA &&
           _attach_coord_signature(panel, attach) != 0;
}



/**
 * Return the attachment of a visual on a panel, or NULL.
 *
 * A-3 keeps one coordinate binding per visual and panel, so the first attachment speaks for all.
 *
 * @param panel the panel
 * @param visual the visual
 * @return the attachment, or NULL
 */
const DvzPanelAttach* _panel_visual_attach(const DvzPanel* panel, const DvzVisual* visual)
{
    if (panel == NULL || visual == NULL)
        return NULL;
    for (uint32_t i = 0; i < panel->visual_count; i++)
        if (panel->visuals[i].visual == visual)
            return &panel->visuals[i];
    return NULL;
}



/**
 * Map one DATA value through the attachment's bound domain scale on one dimension.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param dim the dimension
 * @param x DATA value
 * @return scaled value
 */
double _attach_scale_forward(
    const DvzPanel* panel, const DvzPanelAttach* attach, DvzDim dim, double x)
{
    return _axis_scale_forward(_attach_axis_scale(panel, attach, dim), x);
}



/**
 * Map one scaled value back through the attachment's bound domain scale on one dimension.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param dim the dimension
 * @param y scaled value
 * @return DATA value
 */
double _attach_scale_inverse(
    const DvzPanel* panel, const DvzPanelAttach* attach, DvzDim dim, double y)
{
    return _axis_scale_inverse(_attach_axis_scale(panel, attach, dim), y);
}



/**
 * Map one DATA value through one panel dimension's scale.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param x DATA value
 * @return scaled value
 */
double _panel_scale_forward(const DvzPanel* panel, DvzDim dim, double x)
{
    return _axis_scale_forward(_panel_axis_scale(panel, dim), x);
}



/**
 * Map one scaled value back through one panel dimension's scale.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param y scaled value
 * @return DATA value
 */
double _panel_scale_inverse(const DvzPanel* panel, DvzDim dim, double y)
{
    return _axis_scale_inverse(_panel_axis_scale(panel, dim), y);
}



/**
 * Return whether DATA domain endpoints are in a panel dimension's scale domain.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param min first endpoint
 * @param max second endpoint
 * @return whether a log axis gets positive endpoints (always true otherwise)
 */
bool _panel_scale_domain_valid(const DvzPanel* panel, DvzDim dim, double min, double max)
{
    const DvzAxisScaleDesc* scale = _panel_axis_scale(panel, dim);
    if (scale == NULL || scale->kind != DVZ_AXIS_SCALE_LOG)
        return true;
    return isfinite(min) && isfinite(max) && min > 0.0 && max > 0.0;
}



/**
 * Map DATA domain endpoints to scaled endpoints.
 *
 * A log domain with a non-positive endpoint (stored before the scale was set) resolves to
 * [1, 10] (Matplotlib's LogLocator.nonsingular default), keeping its orientation.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param min first DATA endpoint
 * @param max second DATA endpoint
 * @param out_min first scaled endpoint
 * @param out_max second scaled endpoint
 */
void _panel_scale_domain(
    const DvzPanel* panel, DvzDim dim, double min, double max, double* out_min, double* out_max)
{
    _axis_scale_domain_with(_panel_axis_scale(panel, dim), min, max, out_min, out_max);
}



/**
 * Map DATA domain endpoints to scaled endpoints through one scale (NULL for linear).
 *
 * @param scale the scale, or NULL
 * @param min first DATA endpoint
 * @param max second DATA endpoint
 * @param out_min first scaled endpoint
 * @param out_max second scaled endpoint
 */
void _axis_scale_domain_with(
    const DvzAxisScaleDesc* scale, double min, double max, double* out_min, double* out_max)
{
    ANN(out_min);
    ANN(out_max);
    if (scale == NULL)
    {
        *out_min = min;
        *out_max = max;
        return;
    }
    if (scale->kind == DVZ_AXIS_SCALE_LOG &&
        !(isfinite(min) && isfinite(max) && min > 0.0 && max > 0.0))
    {
        bool reversed = max < min;
        min = reversed ? DVZ_AXIS_SCALE_LOG_DEFAULT_MAX : DVZ_AXIS_SCALE_LOG_DEFAULT_MIN;
        max = reversed ? DVZ_AXIS_SCALE_LOG_DEFAULT_MIN : DVZ_AXIS_SCALE_LOG_DEFAULT_MAX;
    }
    *out_min = _axis_scale_forward(scale, min);
    *out_max = _axis_scale_forward(scale, max);
}



/**
 * Map one DATA value through the scale of the domain an axis draws.
 *
 * @param axis the axis
 * @param x DATA value
 * @return scaled value
 */
double _axis_domain_forward(const DvzAxis* axis, double x)
{
    return _axis_scale_forward(_axis_domain_scale(axis), x);
}



/**
 * Map one scaled value back through the scale of the domain an axis draws.
 *
 * @param axis the axis
 * @param y scaled value
 * @return DATA value
 */
double _axis_domain_inverse(const DvzAxis* axis, double y)
{
    return _axis_scale_inverse(_axis_domain_scale(axis), y);
}



/**
 * Map DATA endpoints to scaled endpoints through the scale of the domain an axis draws.
 *
 * @param axis the axis
 * @param min first DATA endpoint
 * @param max second DATA endpoint
 * @param out_min first scaled endpoint
 * @param out_max second scaled endpoint
 */
void _axis_domain_scale_endpoints(
    const DvzAxis* axis, double min, double max, double* out_min, double* out_max)
{
    _axis_scale_domain_with(_axis_domain_scale(axis), min, max, out_min, out_max);
}



/**
 * Return the panel owning one controller in a scene, if any.
 *
 * @param scene the scene
 * @param controller the controller
 * @return the panel, or NULL
 */
static DvzPanel* _axis_scale_controller_panel(DvzScene* scene, const DvzController* controller)
{
    ANN(scene);
    if (controller == NULL)
        return NULL;
    for (uint32_t fi = 0; fi < scene->figure_count; fi++)
    {
        DvzFigure* figure = &scene->figures[fi];
        for (uint32_t pi = 0; pi < figure->panel_count; pi++)
        {
            DvzPanel* panel = &figure->panels[pi];
            for (uint32_t c = 0; c < 3; c++)
                if (panel->controllers[c] == controller)
                    return panel;
        }
    }
    return NULL;
}



/**
 * Return whether a controller link shares one panel dimension.
 *
 * @param link the link
 * @param dim the dimension
 * @return whether pan, zoom or the matching extent component is linked
 */
static bool _axis_scale_link_shares_dim(const DvzControllerLink* link, DvzDim dim)
{
    ANN(link);
    uint32_t mask = (uint32_t)DVZ_CONTROLLER_LINK_PAN | (uint32_t)DVZ_CONTROLLER_LINK_ZOOM |
                    (uint32_t)(dim == DVZ_DIM_X ? DVZ_CONTROLLER_LINK_EXTENT_X
                                                : DVZ_CONTROLLER_LINK_EXTENT_Y);
    return link->active && (link->components & mask) != 0;
}



/**
 * Return whether two controllers can be linked without mixing axis scales.
 *
 * A link group owns one scale per shared dimension: dvz_panel_set_scale() applies to every
 * linked panel, and pan or zoom propagates in scaled space. Linking panels whose scales differ
 * on a shared dimension is refused; controllers not attached to a panel are not checked.
 *
 * @param scene the scene
 * @param source the source controller
 * @param target the target controller
 * @param components the link components
 * @return whether the panels agree on every shared dimension
 */
bool _axis_scale_link_compatible(
    DvzScene* scene, const DvzController* source, const DvzController* target,
    uint32_t components)
{
    ANN(scene);
    DvzPanel* a = _axis_scale_controller_panel(scene, source);
    DvzPanel* b = _axis_scale_controller_panel(scene, target);
    if (a == NULL || b == NULL || a == b)
        return true;
    if (_panel_projected(a) || _panel_projected(b))
    {
        log_error("controller link refused: a panel with a coordinate projection cannot be linked "
                  "(v1)");
        return false;
    }
    const DvzControllerLink probe = {.components = components, .active = true};
    const DvzAxisScaleDesc linear = dvz_axis_scale_desc();
    const DvzDim dims[2] = {DVZ_DIM_X, DVZ_DIM_Y};
    for (uint32_t d = 0; d < 2; d++)
    {
        if (!_axis_scale_link_shares_dim(&probe, dims[d]))
            continue;
        const DvzAxisScaleDesc* sa = _panel_axis_scale(a, dims[d]);
        const DvzAxisScaleDesc* sb = _panel_axis_scale(b, dims[d]);
        if (!_axis_scale_equal(sa != NULL ? sa : &linear, sb != NULL ? sb : &linear))
        {
            log_error(
                "controller link refused: the linked panels have different %s axis scales; set "
                "the same scale on both panels first",
                d == 0 ? "x" : "y");
            return false;
        }
    }
    return true;
}



/**
 * Collect the panels sharing one dimension with a panel through controller links.
 *
 * @param panel the starting panel
 * @param dim the dimension
 * @param out output panels, the starting panel first
 * @param capacity output capacity
 * @return the panel count
 */
static uint32_t
_axis_scale_link_group(DvzPanel* panel, DvzDim dim, DvzPanel** out, uint32_t capacity)
{
    ANN(panel);
    ANN(out);
    uint32_t count = 0;
    out[count++] = panel;
    DvzScene* scene = panel->figure != NULL ? panel->figure->scene : NULL;
    if (scene == NULL)
        return count;
    // Transitive closure over the scene's links, both directions.
    for (uint32_t head = 0; head < count; head++)
    {
        const DvzPanel* current = out[head];
        for (uint32_t li = 0; li < scene->controller_link_count; li++)
        {
            const DvzControllerLink* link = &scene->controller_links[li];
            if (!_axis_scale_link_shares_dim(link, dim))
                continue;
            DvzPanel* a = _axis_scale_controller_panel(scene, link->source);
            DvzPanel* b = _axis_scale_controller_panel(scene, link->target);
            DvzPanel* other = a == current ? b : (b == current ? a : NULL);
            if (other == NULL)
                continue;
            bool seen = false;
            for (uint32_t k = 0; k < count && !seen; k++)
                seen = out[k] == other;
            if (!seen && count < capacity)
                out[count++] = other;
        }
    }
    return count;
}



bool _panel_has_controller_links(DvzPanel* panel)
{
    if (panel == NULL)
        return false;
    DvzPanel* group[2] = {0};
    return _axis_scale_link_group(panel, DVZ_DIM_X, group, 2) > 1 ||
           _axis_scale_link_group(panel, DVZ_DIM_Y, group, 2) > 1;
}



/**
 * Check sealed mixed DATA positions before a linked scale change is committed.
 *
 * @param panel a member of the linked scale group
 * @param dim dimension to change
 * @param scale canonical candidate scale
 * @return true when each DATA component remains representable
 */
static bool _mixed_scale_valid(
    const DvzPanel* panel, DvzDim dim, const DvzAxisScaleDesc* scale)
{
    if (scale->kind == DVZ_AXIS_SCALE_LINEAR)
        return true;
    DvzPlotFractionAxis fraction = dim == DVZ_DIM_X ? DVZ_PLOT_FRACTION_AXIS_X :
                                                    DVZ_PLOT_FRACTION_AXIS_Y;
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* attach = &panel->visuals[i];
        if (attach->fraction_axis == DVZ_PLOT_FRACTION_AXIS_NONE ||
            attach->fraction_axis == fraction)
            continue;
        DvzVisualDataView positions = {0};
        if (dvz_visual_data(attach->visual, "position", &positions) != DVZ_OK ||
            positions.data == NULL || positions.item_size != sizeof(vec3))
            return false;
        const uint8_t* bytes = positions.data;
        for (uint64_t j = 0; j < positions.item_count; j++)
        {
            vec3 position = {0};
            memcpy(position, bytes + j * sizeof(vec3), sizeof(vec3));
            if ((scale->kind == DVZ_AXIS_SCALE_LOG && position[dim] <= 0.0f) ||
                !isfinite((float)_axis_scale_forward(scale, position[dim])))
                return false;
        }
    }
    return true;
}



/**
 * Store a canonical scale on one panel dimension and invalidate what depends on it.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param scale the canonical scale
 */
static void _axis_scale_store(DvzPanel* panel, DvzDim dim, const DvzAxisScaleDesc* scale)
{
    ANN(panel);
    ANN(scale);
    DvzAxisScaleDesc* slot = &panel->axis_scales[(uint32_t)dim];
    bool same = _axis_scale_equal(slot, scale);
    *slot = *scale;
    if (same)
        return;
    DvzAxis* axis = _panel_axis_slot(panel, dim);
    if (axis != NULL)
    {
        axis->tick_lstep = 0.0;
        axis->tick_cache_valid = false;
        axis->dirty = true;
        axis->version++;
    }
    panel->pan_reserve = (DvzPanReserve){0};
    _scene_panel_view_dirty(panel);
    _scene_notify_request_frame(panel->figure);
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzAxisScaleDesc dvz_axis_scale_desc(void)
{
    return (DvzAxisScaleDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzAxisScaleDesc),
        .kind = DVZ_AXIS_SCALE_LINEAR,
        .nonpositive = DVZ_AXIS_SCALE_NONPOSITIVE_CLIP,
        .base = 10.0,
        .linthresh = DVZ_AXIS_SCALE_DEFAULT_LINTHRESH,
        .linscale = 1.0,
    };
}



DvzResult dvz_panel_set_scale(DvzPanel* panel, DvzDim dim, const DvzAxisScaleDesc* desc)
{
    if (panel == NULL || (dim != DVZ_DIM_X && dim != DVZ_DIM_Y))
        return DVZ_ERROR;
    DvzAxisScaleDesc scale = desc != NULL ? *desc : dvz_axis_scale_desc();
    if (!_axis_scale_desc_validate(&scale))
        return DVZ_ERROR;
    scale = _axis_scale_canonical(&scale);
    if (!_panel_coord_scale_valid(panel, dim, &scale))
        return DVZ_ERROR;

    DvzPanel* group[DVZ_SCENE_MAX_PANELS * DVZ_SCENE_MAX_FIGURES] = {0};
    uint32_t count = _axis_scale_link_group(
        panel, dim, group, (uint32_t)(sizeof(group) / sizeof(group[0])));
    for (uint32_t i = 0; i < count; i++)
        if (!_mixed_scale_valid(group[i], dim, &scale))
            return DVZ_ERROR;
    for (uint32_t i = 0; i < count; i++)
        _axis_scale_store(group[i], dim, &scale);
    return DVZ_OK;
}



DvzResult dvz_panel_set_scale_at(
    DvzPanel* panel, DvzDim dim, uint32_t index, const DvzAxisScaleDesc* desc)
{
    if (index == 0)
        return dvz_panel_set_scale(panel, dim, desc);
    if (panel == NULL || (dim != DVZ_DIM_X && dim != DVZ_DIM_Y))
        return DVZ_ERROR;
    DvzAxis* twin = _scene_panel_twin_axis(panel, dim);
    if (index != 1 || twin == NULL)
    {
        log_error(
            "attach.domain_unavailable: %s domain %u does not exist on this panel",
            dim == DVZ_DIM_X ? "X" : "Y", index);
        return DVZ_ERROR;
    }
    DvzAxisScaleDesc scale = desc != NULL ? *desc : dvz_axis_scale_desc();
    if (!_axis_scale_desc_validate(&scale))
        return DVZ_ERROR;
    scale = _axis_scale_canonical(&scale);
    // A twin scale stays on its panel: controller links act on primary domains only.
    DvzAxisScaleDesc* slot = &panel->twin_scales[(uint32_t)dim];
    if (_axis_scale_equal(slot, &scale))
        return DVZ_OK;
    *slot = scale;
    twin->tick_lstep = 0.0;
    twin->tick_cache_valid = false;
    twin->dirty = true;
    twin->version++;
    panel->pan_reserve = (DvzPanReserve){0};
    _scene_panel_view_dirty(panel);
    _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



bool dvz_panel_scale(const DvzPanel* panel, DvzDim dim, DvzAxisScaleDesc* out)
{
    if (panel == NULL || out == NULL || (dim != DVZ_DIM_X && dim != DVZ_DIM_Y))
        return false;
    const DvzAxisScaleDesc* scale = _panel_axis_scale(panel, dim);
    *out = scale != NULL ? *scale : dvz_axis_scale_desc();
    return true;
}



DvzResult dvz_axis_scale_forward(
    const DvzAxisScaleDesc* desc, uint64_t count, const double* values, double* out)
{
    if (!_axis_scale_desc_validate(desc) || (count > 0 && (values == NULL || out == NULL)))
        return DVZ_ERROR;
    for (uint64_t i = 0; i < count; i++)
        out[i] = _axis_scale_forward(desc, values[i]);
    return DVZ_OK;
}



DvzResult dvz_axis_scale_inverse(
    const DvzAxisScaleDesc* desc, uint64_t count, const double* values, double* out)
{
    if (!_axis_scale_desc_validate(desc) || (count > 0 && (values == NULL || out == NULL)))
        return DVZ_ERROR;
    for (uint64_t i = 0; i < count; i++)
        out[i] = _axis_scale_inverse(desc, values[i]);
    return DVZ_OK;
}
