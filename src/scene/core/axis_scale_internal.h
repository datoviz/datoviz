/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Per-axis panel scales: the float64 forward/inverse pair and panel helpers                    */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

/* Matplotlib LogTransform maps x <= 0 to -1000 (in log-base units) with nonpositive='clip'. */
#define DVZ_AXIS_SCALE_CLIP_DECADES 1000.0

/* Log axis domain used while the stored domain has a non-positive endpoint (Matplotlib's
 * LogLocator.nonsingular default). */
#define DVZ_AXIS_SCALE_LOG_DEFAULT_MIN 1.0
#define DVZ_AXIS_SCALE_LOG_DEFAULT_MAX 10.0



/*************************************************************************************************/
/*  Forward declarations                                                                         */
/*************************************************************************************************/

typedef struct DvzPanel DvzPanel;
typedef struct DvzPanelAttach DvzPanelAttach;
typedef struct DvzVisual DvzVisual;



/*************************************************************************************************/
/*  Scale math                                                                                   */
/*************************************************************************************************/

/**
 * Return whether a scale descriptor is the identity.
 *
 * @param scale the scale, or NULL for linear
 * @return whether the scale is linear
 */
bool _axis_scale_is_linear(const DvzAxisScaleDesc* scale);


/**
 * Map one DATA value to scaled space (float64). Linear returns the value unchanged.
 *
 * @param scale the scale, or NULL for linear
 * @param x DATA value
 * @return scaled value: log10(x), the clip sentinel, or NaN (mask)
 */
double _axis_scale_forward(const DvzAxisScaleDesc* scale, double x);


/**
 * Map one scaled value back to DATA (float64). Linear returns the value unchanged.
 *
 * @param scale the scale, or NULL for linear
 * @param y scaled value
 * @return DATA value
 */
double _axis_scale_inverse(const DvzAxisScaleDesc* scale, double y);


/**
 * Return the scaled value of `x <= 0` on a clipping log axis: -1000 * log10(base).
 *
 * @param scale a log scale
 * @return the clip value in log10 units
 */
double _axis_scale_log_clip_value(const DvzAxisScaleDesc* scale);
double _axis_scale_symlog_slope(const DvzAxisScaleDesc* scale);


/**
 * Return the signature of an (X, Y) scale pair: 0 when both are linear.
 *
 * @param sx X scale, or NULL for linear
 * @param sy Y scale, or NULL for linear
 * @return the signature
 */
uint64_t _axis_scale_pair_signature(const DvzAxisScaleDesc* sx, const DvzAxisScaleDesc* sy);


/**
 * Transform vec3 float positions through the X and Y scales; Z is copied.
 *
 * Every row is evaluated in float64 and stored as float32. Row count and order are kept.
 *
 * @param sx X scale
 * @param sy Y scale
 * @param src source rows (3 floats each)
 * @param dst destination rows (3 floats each), may alias src
 * @param count row count
 */
void _axis_scale_transform_vec3(
    const DvzAxisScaleDesc* sx, const DvzAxisScaleDesc* sy, const float* src, float* dst,
    uint64_t count);



/*************************************************************************************************/
/*  Panel helpers                                                                                */
/*************************************************************************************************/

/**
 * Return the scale of one panel dimension, or NULL for linear or a non-2D dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @return the nonlinear scale, or NULL
 */
const DvzAxisScaleDesc* _panel_axis_scale(const DvzPanel* panel, DvzDim dim);

/** Return the nonlinear scale of one domain (0 primary, 1 twin), or NULL. */
const DvzAxisScaleDesc* _panel_axis_scale_at(const DvzPanel* panel, DvzDim dim, uint32_t index);

/** Return the nonlinear scale of the domain an axis draws, or NULL (linear or secondary). */
const DvzAxisScaleDesc* _axis_domain_scale(const DvzAxis* axis);

/** Map one DATA value through the scale of the domain an axis draws. */
double _axis_domain_forward(const DvzAxis* axis, double x);

/** Map one scaled value back through the scale of the domain an axis draws. */
double _axis_domain_inverse(const DvzAxis* axis, double y);

/** Map DATA endpoints to scaled endpoints through the scale of an axis' domain. */
void _axis_domain_scale_endpoints(
    const DvzAxis* axis, double min, double max, double* out_min, double* out_max);

/** Map DATA endpoints to scaled endpoints through one scale (NULL for linear). */
void _axis_scale_domain_with(
    const DvzAxisScaleDesc* scale, double min, double max, double* out_min, double* out_max);


/**
 * Return whether one panel has a nonlinear X or Y scale.
 *
 * @param panel the panel
 * @return whether a scale is nonlinear
 */
bool _panel_has_axis_scale(const DvzPanel* panel);


/**
 * Return the scale signature of one panel's primary domains: 0 when both axes are linear.
 *
 * Draws, queries and caches use _attach_coord_signature(); this panel-only form describes the
 * primary domains (guides, panel coordinate conversions) and is kept for the negative control.
 *
 * @param panel the panel
 * @return the signature
 */
uint64_t _panel_axis_scale_signature(const DvzPanel* panel);


/**
 * Return whether an attachment's bound X and Y domains exist on its panel.
 *
 * @param panel the panel
 * @param attach the attachment
 * @return whether both bound domains resolve (only primary domains exist before twin domains)
 */
bool _attach_binding_resolved(const DvzPanel* panel, const DvzPanelAttach* attach);


/**
 * Return the scale of an attachment's bound domain on one dimension, or NULL for linear.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param dim the dimension
 * @return the nonlinear scale, or NULL
 */
const DvzAxisScaleDesc*
_attach_axis_scale(const DvzPanel* panel, const DvzPanelAttach* attach, DvzDim dim);


/**
 * Return the coordinate signature of one attachment: 0 for an identity chain.
 *
 * Equal signatures mean equal derived positions, whatever the domains.
 *
 * @param panel the panel
 * @param attach the attachment
 * @return the signature
 */
uint64_t _attach_coord_signature(const DvzPanel* panel, const DvzPanelAttach* attach);


/**
 * Return whether an attachment draws derived (scaled) geometry instead of its source.
 *
 * @param panel the panel
 * @param attach the attachment
 * @return whether it is a DATA attachment with a non-identity or unresolved chain
 */
bool _attach_scaled(const DvzPanel* panel, const DvzPanelAttach* attach);


/**
 * Return the attachment of a visual on a panel, or NULL.
 *
 * @param panel the panel
 * @param visual the visual
 * @return the first attachment (A-3: all attachments of a visual share one binding)
 */
const DvzPanelAttach* _panel_visual_attach(const DvzPanel* panel, const DvzVisual* visual);


/**
 * Map one DATA value through an attachment's bound domain scale.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param dim the dimension
 * @param x DATA value
 * @return scaled value
 */
double _attach_scale_forward(
    const DvzPanel* panel, const DvzPanelAttach* attach, DvzDim dim, double x);


/**
 * Map one scaled value back through an attachment's bound domain scale.
 *
 * @param panel the panel
 * @param attach the attachment
 * @param dim the dimension
 * @param y scaled value
 * @return DATA value
 */
double _attach_scale_inverse(
    const DvzPanel* panel, const DvzPanelAttach* attach, DvzDim dim, double y);


/**
 * Map one DATA value of a panel dimension to scaled space.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param x DATA value
 * @return scaled value
 */
double _panel_scale_forward(const DvzPanel* panel, DvzDim dim, double x);


/**
 * Map one scaled value of a panel dimension back to DATA.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param y scaled value
 * @return DATA value
 */
double _panel_scale_inverse(const DvzPanel* panel, DvzDim dim, double y);


/**
 * Map stored DATA domain endpoints to scaled endpoints.
 *
 * Linear endpoints are returned unchanged. A log domain with a non-positive or non-finite
 * endpoint resolves to [1, 10] in DATA, keeping its orientation.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param min stored first endpoint
 * @param max stored second endpoint
 * @param out_min output scaled first endpoint
 * @param out_max output scaled second endpoint
 */
void _panel_scale_domain(
    const DvzPanel* panel, DvzDim dim, double min, double max, double* out_min, double* out_max);


/**
 * Return whether a DATA domain is valid for the scale of one panel dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @param min first endpoint
 * @param max second endpoint
 * @return false for a non-positive endpoint on a log axis
 */
bool _panel_scale_domain_valid(const DvzPanel* panel, DvzDim dim, double min, double max);

/**
 * Return whether a panel shares a pan, zoom or extent controller link with another panel.
 *
 * @param panel the panel
 * @return whether the panel is linked
 */
bool _panel_has_controller_links(DvzPanel* panel);

bool _axis_scale_link_compatible(
    DvzScene* scene, const DvzController* source, const DvzController* target,
    uint32_t components);
