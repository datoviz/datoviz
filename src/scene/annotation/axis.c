/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 2D axes                                                                                */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/text_visual_bridge.h"
#include "axis_internal.h"
#include "core/axis_scale_internal.h"
#include "core/coord_transform_internal.h"
#include "core/generated_visual_policy.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "stroke/dash.h"


/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define DVZ_AXIS_TICK_POLICY_KNOWN_FLAGS 0u
#define DVZ_AXIS_TICKS_KNOWN_FLAGS 0u
#define DVZ_AXIS_STYLE_KNOWN_FLAGS 0u
#define DVZ_PANEL_AXES_2D_DESC_KNOWN_FLAGS 0u


// DvzAxisTickPolicy size before log_numticks, then before the minor locator, was appended.
#define AXIS_TICK_POLICY_SIZE_V1 ((uint32_t)offsetof(DvzAxisTickPolicy, log_numticks))
#define AXIS_TICK_POLICY_SIZE_V2 ((uint32_t)offsetof(DvzAxisTickPolicy, minor_locator))
// ... and before the major locator was appended.
#define AXIS_TICK_POLICY_SIZE_V3 ((uint32_t)offsetof(DvzAxisTickPolicy, major_locator))
// ... and before the label format and the MULTIPLE locator parameters were appended.
#define AXIS_TICK_POLICY_SIZE_V4 ((uint32_t)offsetof(DvzAxisTickPolicy, label_format))
// Largest fixed or percent label decimal count.
#define AXIS_LABEL_DECIMALS_MAX          15
#define DVZ_AXIS_MIRROR_DESC_KNOWN_FLAGS 0u
#define DVZ_AXIS_MIRROR_KNOWN_PARTS                                                               \
    ((uint32_t)(DVZ_AXIS_MIRROR_MAJOR_MARKS | DVZ_AXIS_MIRROR_SPINE))
// Largest explicit AutoMinorLocator division count.
#define AXIS_MINOR_NDIVS_MAX 100u


/**
 * Check the MULTIPLE_V1 major and MULTIPLE minor locator parameters of a tick policy.
 *
 * MULTIPLE_V1 takes a finite positive base, a finite offset and a non-default label format;
 * the NICE-only fields must keep their defaults so no input is ignored. Other locators take a
 * zero base and offset. MULTIPLE minors need the MULTIPLE_V1 major and a finite positive base.
 *
 * @param policy the policy
 * @return whether the parameters are valid
 */
static bool _axis_tick_policy_check_multiple(const DvzAxisTickPolicy* policy)
{
    ANN(policy);
    const bool multiple = policy->major_locator == DVZ_AXIS_MAJOR_LOCATOR_MULTIPLE_V1;
    const bool minor_multiple = policy->minor_locator == DVZ_AXIS_MINOR_LOCATOR_MULTIPLE;
    if (multiple)
    {
        const DvzAxisTickPolicy def = _axis_default_tick_policy();
        if (!isfinite(policy->major_base) || !(policy->major_base > 0.0) ||
            !isfinite(policy->major_offset) ||
            policy->label_format == DVZ_AXIS_LABEL_FORMAT_DEFAULT ||
            policy->target_count != def.target_count ||
            policy->min_pixel_spacing != def.min_pixel_spacing ||
            policy->minor_per_interval != def.minor_per_interval ||
            policy->log_numticks != def.log_numticks || policy->minor_ndivs != def.minor_ndivs ||
            policy->minor_sub_count != def.minor_sub_count ||
            (policy->minor_locator != DVZ_AXIS_MINOR_LOCATOR_SUBDIVIDE && !minor_multiple))
        {
            log_error("axis.multiple_parameters: MULTIPLE_V1 takes a finite positive base, a "
                      "finite offset and a label format, with SUBDIVIDE or MULTIPLE minors");
            return false;
        }
    }
    else if (policy->major_base != 0.0 || policy->major_offset != 0.0)
    {
        log_error("axis.multiple_parameters: major_base and major_offset need MULTIPLE_V1");
        return false;
    }
    if (minor_multiple)
    {
        if (!multiple || !isfinite(policy->minor_base) || !(policy->minor_base > 0.0))
        {
            log_error("axis.multiple_parameters: MULTIPLE minors need the MULTIPLE_V1 major "
                      "locator and a finite positive minor_base");
            return false;
        }
    }
    else if (policy->minor_base != 0.0)
    {
        log_error("axis.multiple_parameters: minor_base needs MULTIPLE minors");
        return false;
    }
    return true;
}



/**
 * Check the label format fields of a tick policy.
 *
 * DEFAULT keeps every format field at zero. FIXED_V1 takes 0..15 decimals; PERCENT_V1 takes
 * -1 (automatic) or 0..15 decimals, a finite nonzero xmax and a NUL-terminated symbol.
 *
 * @param policy the policy
 * @return whether the format is valid
 */
static bool _axis_tick_policy_check_format(const DvzAxisTickPolicy* policy)
{
    ANN(policy);
    const bool symbol_terminated =
        memchr(policy->label_symbol, '\0', sizeof(policy->label_symbol)) != NULL;
    const bool symbol_empty = policy->label_symbol[0] == '\0';
    bool ok = policy->label_ascii_minus <= 1u;
    switch (policy->label_format)
    {
    case DVZ_AXIS_LABEL_FORMAT_DEFAULT:
        ok = ok && policy->label_decimals == 0 && policy->label_ascii_minus == 0 && symbol_empty &&
             policy->label_xmax == 0.0;
        break;
    case DVZ_AXIS_LABEL_FORMAT_FIXED_V1:
        ok = ok && policy->label_decimals >= 0 &&
             policy->label_decimals <= AXIS_LABEL_DECIMALS_MAX && symbol_empty &&
             policy->label_xmax == 0.0;
        break;
    case DVZ_AXIS_LABEL_FORMAT_PERCENT_V1:
        ok = ok && policy->label_decimals >= -1 &&
             policy->label_decimals <= AXIS_LABEL_DECIMALS_MAX && symbol_terminated &&
             isfinite(policy->label_xmax) && policy->label_xmax != 0.0;
        break;
    default:
        ok = false;
        break;
    }
    if (!ok)
        log_error(
            "axis.label_format_parameters: invalid label format %u fields", policy->label_format);
    return ok;
}



/**
 * Resolve a caller tick policy, accepting the previous ABI size with automatic log ticks.
 *
 * @param policy caller policy, or NULL for defaults
 * @param out resolved policy
 * @return whether the policy is valid
 */
static bool _axis_tick_policy_resolve(const DvzAxisTickPolicy* policy, DvzAxisTickPolicy* out)
{
    ANN(out);
    *out = _axis_default_tick_policy();
    if (policy == NULL)
        return true;
    if ((policy->struct_size == AXIS_TICK_POLICY_SIZE_V1 ||
         policy->struct_size == AXIS_TICK_POLICY_SIZE_V2) &&
        !DVZ_STRUCT_UNKNOWN_FLAGS(policy, DVZ_AXIS_TICK_POLICY_KNOWN_FLAGS))
    {
        // Older callers keep the defaults of the fields appended after their size.
        memcpy(out, policy, policy->struct_size);
        out->struct_size = DVZ_STRUCT_SIZE(DvzAxisTickPolicy);
        return true;
    }
    DvzAxisTickPolicy upgraded = {0};
    if ((policy->struct_size == AXIS_TICK_POLICY_SIZE_V3 ||
         policy->struct_size == AXIS_TICK_POLICY_SIZE_V4) &&
        !DVZ_STRUCT_UNKNOWN_FLAGS(policy, DVZ_AXIS_TICK_POLICY_KNOWN_FLAGS))
    {
        // V3 callers (before major_locator) keep the NICE locator, V4 callers (before
        // label_format) the default labels; both get the full checks below.
        upgraded = _axis_default_tick_policy();
        memcpy(&upgraded, policy, policy->struct_size);
        upgraded.struct_size = DVZ_STRUCT_SIZE(DvzAxisTickPolicy);
        policy = &upgraded;
    }
    else if (!DVZ_STRUCT_VALID(policy, DvzAxisTickPolicy, DVZ_AXIS_TICK_POLICY_KNOWN_FLAGS))
    {
        log_error("invalid axis tick policy ABI");
        return false;
    }
    if (policy->major_locator != DVZ_AXIS_MAJOR_LOCATOR_NICE &&
        policy->major_locator != DVZ_AXIS_MAJOR_LOCATOR_MAXN_INTEGER_V1 &&
        policy->major_locator != DVZ_AXIS_MAJOR_LOCATOR_MULTIPLE_V1)
    {
        log_error("invalid axis major locator %u", policy->major_locator);
        return false;
    }
    if (policy->major_locator == DVZ_AXIS_MAJOR_LOCATOR_MAXN_INTEGER_V1)
    {
        // Parameter-free: every other field must hold its default, so no input is ignored.
        const DvzAxisTickPolicy def = _axis_default_tick_policy();
        if (policy->target_count != def.target_count ||
            policy->min_pixel_spacing != def.min_pixel_spacing ||
            policy->minor_per_interval != def.minor_per_interval ||
            policy->log_numticks != def.log_numticks ||
            policy->minor_locator != def.minor_locator || policy->minor_ndivs != def.minor_ndivs ||
            policy->minor_sub_count != def.minor_sub_count ||
            policy->label_format != DVZ_AXIS_LABEL_FORMAT_DEFAULT)
        {
            log_error("axis.maxn_parameters: MAXN_INTEGER_V1 takes no tick policy parameters");
            return false;
        }
    }
    if (!_axis_tick_policy_check_multiple(policy) || !_axis_tick_policy_check_format(policy))
        return false;
    if (policy->minor_locator != DVZ_AXIS_MINOR_LOCATOR_SUBDIVIDE &&
        policy->minor_locator != DVZ_AXIS_MINOR_LOCATOR_AUTO &&
        policy->minor_locator != DVZ_AXIS_MINOR_LOCATOR_MULTIPLE)
    {
        log_error("invalid axis minor locator %d", (int)policy->minor_locator);
        return false;
    }
    if (policy->minor_ndivs > AXIS_MINOR_NDIVS_MAX ||
        policy->minor_sub_count > DVZ_AXIS_MAX_MINOR_SUBS)
    {
        log_error("axis minor_ndivs must be <= %u and minor_sub_count <= %u",
                  AXIS_MINOR_NDIVS_MAX, DVZ_AXIS_MAX_MINOR_SUBS);
        return false;
    }
    for (uint32_t i = 0; i < policy->minor_sub_count; i++)
    {
        if (!isfinite(policy->minor_subs[i]) || !(policy->minor_subs[i] > 0.0))
        {
            log_error("axis minor_subs must be finite positive values");
            return false;
        }
    }
    *out = *policy;
    return true;
}


static bool _axis_ticks_validate(const DvzAxisTicks* ticks)
{
    if (ticks == NULL)
        return false;
    if (!DVZ_STRUCT_VALID(ticks, DvzAxisTicks, DVZ_AXIS_TICKS_KNOWN_FLAGS))
    {
        log_error("invalid DvzAxisTicks ABI prologue");
        return false;
    }
    if (ticks->count > DVZ_SCENE_MAX_AXIS_TICKS)
        return false;
    if (ticks->count > 0 && ticks->values == NULL)
        return false;
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        if (!isfinite(ticks->values[i]))
            return false;
    }
    return true;
}


// DvzAxisStyle size before the tick-label rotation fields were appended.
#define AXIS_STYLE_SIZE_V1 ((uint32_t)offsetof(DvzAxisStyle, tick_label_angle))
// DvzAxisStyle size before the guide dash fields were appended.
#define AXIS_STYLE_SIZE_V2 ((uint32_t)offsetof(DvzAxisStyle, grid_dash))
// DvzAxisStyle size before the tick direction fields were appended.
#define AXIS_STYLE_SIZE_V3 ((uint32_t)offsetof(DvzAxisStyle, major_tick_direction))
// DvzAxisStyle size before the label color and minor grid fields were appended.
#define AXIS_STYLE_SIZE_V4 ((uint32_t)offsetof(DvzAxisStyle, has_tick_label_color))


/**
 * Resolve a caller axis style, accepting previous ABI sizes with defaults for appended fields.
 *
 * @param style caller style, or NULL for defaults
 * @param axis_dim the axis dimension
 * @param out resolved style
 * @return whether the style is valid for this axis
 */
static bool _axis_style_resolve(const DvzAxisStyle* style, DvzDim axis_dim, DvzAxisStyle* out)
{
    ANN(out);
    *out = _axis_default_style();
    if (style == NULL)
        return true;
    if (style->struct_size == AXIS_STYLE_SIZE_V1 &&
        !DVZ_STRUCT_UNKNOWN_FLAGS(style, DVZ_AXIS_STYLE_KNOWN_FLAGS))
    {
        memcpy(out, style, AXIS_STYLE_SIZE_V1);
        out->struct_size = DVZ_STRUCT_SIZE(DvzAxisStyle);
        return true;
    }
    // Previous ABI sizes keep solid guides (V2), get outward ticks (V2, V3), and keep their
    // label colors without a minor grid (V2 to V4).
    DvzAxisStyle upgraded = {0};
    if ((style->struct_size == AXIS_STYLE_SIZE_V2 || style->struct_size == AXIS_STYLE_SIZE_V3 ||
         style->struct_size == AXIS_STYLE_SIZE_V4) &&
        !DVZ_STRUCT_UNKNOWN_FLAGS(style, DVZ_AXIS_STYLE_KNOWN_FLAGS))
    {
        upgraded = _axis_default_style();
        memcpy(&upgraded, style, style->struct_size);
        upgraded.struct_size = DVZ_STRUCT_SIZE(DvzAxisStyle);
        style = &upgraded;
    }
    if (!DVZ_STRUCT_VALID(style, DvzAxisStyle, DVZ_AXIS_STYLE_KNOWN_FLAGS))
    {
        log_error("invalid axis style ABI");
        return false;
    }
    // Guide dashes follow the path dash contract; an invalid pattern rejects the whole style.
    const DvzStrokeDash* dashes[5] = {
        &style->grid_dash, &style->spine_dash, &style->major_tick_dash, &style->minor_tick_dash,
        &style->minor_grid_dash};
    const char* names[5] = {
        "axis grid dash", "axis spine dash", "axis major tick dash", "axis minor tick dash",
        "axis minor grid dash"};
    for (uint32_t i = 0; i < 5; i++)
    {
        DvzStrokeDashResolved resolved = {0};
        if (!_stroke_dash_resolve(dashes[i], names[i], &resolved))
            return false;
    }
    if (!isfinite(style->tick_label_angle) ||
        (uint32_t)style->tick_label_anchor > (uint32_t)DVZ_AXIS_TICK_LABEL_ANCHOR_RIGHT)
    {
        log_error("invalid axis tick-label angle or anchor");
        return false;
    }
    if ((uint32_t)style->major_tick_direction > (uint32_t)DVZ_AXIS_TICK_DIRECTION_INOUT ||
        (uint32_t)style->minor_tick_direction > (uint32_t)DVZ_AXIS_TICK_DIRECTION_INOUT)
    {
        log_error("invalid axis tick direction");
        return false;
    }
    if (!isfinite(style->minor_grid_width) || style->minor_grid_width < 0.0f)
    {
        log_error("invalid axis minor grid width");
        return false;
    }
    if (axis_dim != DVZ_DIM_X && (style->tick_label_angle != 0.0f ||
                                  style->tick_label_anchor != DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER))
    {
        log_error("rotated tick labels are only supported on the X axis");
        return false;
    }
    *out = *style;
    return true;
}


static bool _panel_axes_2d_desc_validate(const DvzPanelAxes2DDesc* desc)
{
    if (desc == NULL)
        return true;
    if (!DVZ_STRUCT_VALID(desc, DvzPanelAxes2DDesc, DVZ_PANEL_AXES_2D_DESC_KNOWN_FLAGS))
    {
        log_error("invalid panel 2D axes descriptor ABI");
        return false;
    }
    return true;
}



/**
 * Return the default WIP axis tick policy.
 *
 * @return default axis tick policy
 */
DvzAxisTickPolicy _axis_default_tick_policy(void)
{
    return (DvzAxisTickPolicy){
        DVZ_STRUCT_INIT_FIELDS(DvzAxisTickPolicy),
        .target_count = 6,
        .min_pixel_spacing = 100.0f,
        .minor_per_interval = 4,
    };
}



/**
 * Return whether an axis can take the MAXN_INTEGER_V1 locator.
 *
 * @param axis the axis
 * @return whether the axis is a primary linear 2D axis without conflicting tick authority
 */
bool _axis_committed_mode(const DvzAxis* axis)
{
    ANN(axis);
    return axis->tick_policy.major_locator != DVZ_AXIS_MAJOR_LOCATOR_NICE ||
           axis->tick_policy.label_format != DVZ_AXIS_LABEL_FORMAT_DEFAULT;
}



bool _axis_maxn_axis_supported(const DvzAxis* axis)
{
    ANN(axis);
    if (axis->role != 0 || axis->calendar_enabled || axis->explicit_ticks_enabled ||
        axis->explicit_minor_enabled || axis->units != NULL || axis->datetime_format != NULL)
        return false;
    if (axis->panel != NULL && (axis->panel->axes3d != NULL || axis->panel->polar_axes != NULL))
        return false;
    return _axis_tick_scale(axis) == NULL;
}



/**
 * Clear the committed MAXN readings; the next regeneration resolves them again.
 *
 * @param axis the axis
 */
void _axis_maxn_reset(DvzAxis* axis)
{
    ANN(axis);
    axis->maxn_status = _axis_committed_mode(axis) ? DVZ_AXIS_MAJOR_STATUS_PENDING
                                                   : DVZ_AXIS_MAJOR_STATUS_NOT_APPLICABLE;
    axis->maxn_reason = DVZ_AXIS_MAJOR_REASON_NONE;
    axis->maxn_count = 0;
    memset(axis->maxn_values, 0, sizeof(axis->maxn_values));
    memset(axis->maxn_labels, 0, sizeof(axis->maxn_labels));
}


/**
 * Return the default WIP axis line and text style.
 *
 * @return default axis style
 */
DvzAxisStyle _axis_default_style(void)
{
    return (DvzAxisStyle){
        DVZ_STRUCT_INIT_FIELDS(DvzAxisStyle),
        .spine_width = 1.0f,
        .major_tick_width = 1.0f,
        .minor_tick_width = 1.0f,
        .grid_width = 1.0f,
        .major_tick_length = 9.0f,
        .minor_tick_length = 5.0f,
        .reserve_px = 0.0f,
        .tick_gap_px = AXIS_TEXT_TICK_GAP,
        .label_gap_px = AXIS_TEXT_LABEL_GAP,
        .tick_size_px = AXIS_TEXT_TICK_SIZE,
        .label_size_px = AXIS_TEXT_LABEL_SIZE,
        .text_renderer = DVZ_TEXT_RENDERER_MSDF_ATLAS,
        .plot_margin_left = 0.0f,
        .plot_margin_right = 0.0f,
        .plot_margin_bottom = 0.0f,
        .plot_margin_top = 0.0f,
        .spine_color = {220, 220, 220, 255},
        .major_tick_color = {220, 220, 220, 255},
        .minor_tick_color = {170, 170, 170, 220},
        .grid_color = {90, 95, 105, 180},
        .show_spine = true,
        .show_major_ticks = true,
        .show_minor_ticks = true,
        .show_grid = false,
        .show_tick_labels = true,
        .tick_label_angle = 0.0f,
        .tick_label_anchor = DVZ_AXIS_TICK_LABEL_ANCHOR_CENTER,
        .grid_dash = dvz_stroke_dash(),
        .spine_dash = dvz_stroke_dash(),
        .major_tick_dash = dvz_stroke_dash(),
        .minor_tick_dash = dvz_stroke_dash(),
        .major_tick_direction = DVZ_AXIS_TICK_DIRECTION_OUT,
        .minor_tick_direction = DVZ_AXIS_TICK_DIRECTION_OUT,
        .has_tick_label_color = false,
        .has_axis_label_color = false,
        .show_minor_grid = false,
        .tick_label_color = {220, 220, 220, 255},
        .axis_label_color = {220, 220, 220, 255},
        .minor_grid_color = {90, 95, 105, 180},
        .minor_grid_width = 1.0f,
        .minor_grid_dash = dvz_stroke_dash(),
    };
}



/**
 * Split one tick length into its parts outside and inside the plot edge.
 *
 * @param direction the tick direction
 * @param length tick length
 * @param out_outward output length outside the plot edge
 * @param out_inward output length inside the plot edge
 */
void _axis_tick_span(
    DvzAxisTickDirection direction, float length, float* out_outward, float* out_inward)
{
    ANN(out_outward);
    ANN(out_inward);
    if (!(length > 0.0f) || !isfinite(length))
        length = 0.0f;
    switch (direction)
    {
    case DVZ_AXIS_TICK_DIRECTION_IN:
        *out_outward = 0.0f;
        *out_inward = length;
        break;
    case DVZ_AXIS_TICK_DIRECTION_INOUT:
        *out_outward = 0.5f * length;
        *out_inward = 0.5f * length;
        break;
    case DVZ_AXIS_TICK_DIRECTION_OUT:
    default:
        *out_outward = length;
        *out_inward = 0.0f;
        break;
    }
}



/**
 * Return how far the shown tick marks of one axis extend outside the plot edge.
 *
 * Text and layout bands start after this extent, in unscaled logical pixels.
 *
 * @param axis the axis
 * @return outward tick extent in logical pixels
 */
float _axis_tick_outward_px(const DvzAxis* axis)
{
    ANN(axis);
    float extent = 0.0f;
    float outward = 0.0f;
    float inward = 0.0f;
    if (axis->style.show_major_ticks)
    {
        _axis_tick_span(
            axis->style.major_tick_direction, axis->style.major_tick_length, &outward, &inward);
        extent = fmaxf(extent, outward);
    }
    if (axis->style.show_minor_ticks)
    {
        _axis_tick_span(
            axis->style.minor_tick_direction, axis->style.minor_tick_length, &outward, &inward);
        extent = fmaxf(extent, outward);
    }
    return extent;
}



/**
 * Return how far the spine and the outward ticks of one axis reach past its plot edge.
 *
 * The spine lies just outside the plot and outward ticks start on its centre, so with a shown
 * spine this is the larger of the spine width and half the spine width plus the outward tick
 * extent. Pixel snapping can move the drawn spine up to one pixel further out; text placement
 * uses _axis_mark_outward_drawn_px() for the drawn extent.
 *
 * @param axis the axis
 * @return outward mark extent in unscaled logical pixels
 */
float _axis_mark_outward_px(const DvzAxis* axis)
{
    ANN(axis);
    float ticks = _axis_tick_outward_px(axis);
    float width = axis->style.spine_width;
    if (!axis->style.show_spine || !(width > 0.0f) || !isfinite(width))
        return ticks;
    return 0.5f * width + fmaxf(0.5f * width, ticks);
}



/**
 * Return whether a dimension is supported by the first WIP 2D axis slice.
 *
 * @param dim the dimension
 * @return true for X/Y
 */
bool _axis_dim_supported(DvzDim dim)
{
    return dim == DVZ_DIM_X || dim == DVZ_DIM_Y;
}



/**
 * Mark one axis layout and derived visuals dirty.
 *
 * @param axis the axis
 */
void _axis_mark_dirty(DvzAxis* axis)
{
    if (axis != NULL && axis->panel != NULL)
        axis->panel->pan_reserve = (DvzPanReserve){0};
    _axis_mark_view_dirty(axis);
}



/**
 * Refresh a derived view without treating layout feedback as an authored edit.
 *
 * @param axis the affected axis
 */
void _axis_mark_view_dirty(DvzAxis* axis)
{
    if (axis == NULL)
        return;
    axis->tick_cache_valid = false;
    axis->dirty = true;
    axis->version++;
    _scene_panel_refresh_axis_reserve(axis->panel);
    _scene_notify_request_frame(axis->panel != NULL ? axis->panel->figure : NULL);
}



/**
 * Return the panel-owned axis slot for a supported dimension.
 *
 * @param panel the panel
 * @param dim the dimension
 * @return the axis slot, or NULL
 */
DvzAxis* _panel_axis_slot(DvzPanel* panel, DvzDim dim)
{
    if (panel == NULL || !_axis_dim_supported(dim))
        return NULL;
    return &panel->axes[(uint32_t)dim];
}


/**
 * Initialize one panel-owned axis slot if it has not been initialized yet.
 *
 * @param axis the axis
 * @param panel the owning panel
 * @param dim the dimension
 */
void _axis_init(DvzAxis* axis, DvzPanel* panel, DvzDim dim)
{
    ANN(axis);
    ANN(panel);
    if (axis->panel != NULL)
        return;
    axis->panel = panel;
    axis->dim = dim;
    axis->enabled = false;
    axis->dirty = true;
    axis->domain_set = false;
    axis->domain = (DvzDataDomain){.min = -1.0, .max = +1.0};
    axis->tick_policy = _axis_default_tick_policy();
    axis->style = _axis_default_style();
    axis->grid_paint = dvz_grid_paint_desc();
    axis->grid_paint_warned = false;
    axis->tick_cache_valid = false;
}


/**
 * Return the visual-space plot interval for one axis dimension.
 *
 * @param axis the axis
 * @param out_min output plot minimum
 * @param out_max output plot maximum
 */
void _axis_plot_interval(const DvzAxis* axis, float* out_min, float* out_max)
{
    ANN(axis);
    ANN(out_min);
    ANN(out_max);
    const DvzAxisStyle* style = &axis->style;
    float plot[4] = {-1.0f, +1.0f, -1.0f, +1.0f};
    if (axis->panel != NULL)
        _scene_panel_plot_visual_rect(axis->panel, plot);
    if (axis->dim == DVZ_DIM_X)
    {
        *out_min = plot[0] + style->plot_margin_left;
        *out_max = plot[1] - style->plot_margin_right;
    }
    else
    {
        *out_min = plot[2] + style->plot_margin_bottom;
        *out_max = plot[3] - style->plot_margin_top;
    }
    if (*out_max <= *out_min)
    {
        *out_min = -1.0f;
        *out_max = +1.0f;
    }
}



/**
 * Map one data coordinate to fixed visual coordinates for an interval.
 *
 * @param value data value
 * @param min interval minimum
 * @param max interval maximum
 * @return visual coordinate
 */
float _axis_data_to_visual(
    double value, double min, double max, float visual_min, float visual_max)
{
    double denom = max - min;
    if (fabs(denom) < AXIS_EPS)
        return 0.0f;
    double t = (value - min) / denom;
    return (float)((double)visual_min + ((double)visual_max - (double)visual_min) * t);
}



/**
 * Map one data coordinate of an axis to fixed visual coordinates through the axis scale.
 *
 * The value and the interval endpoints go through the panel's scale for the axis dimension
 * before the linear interpolation; a linear axis matches `_axis_data_to_visual()`.
 *
 * @param axis the axis
 * @param value data value
 * @param min interval minimum (data)
 * @param max interval maximum (data)
 * @param visual_min visual coordinate of min
 * @param visual_max visual coordinate of max
 * @return visual coordinate
 */
float _axis_scaled_data_to_visual(
    const DvzAxis* axis, double value, double min, double max, float visual_min,
    float visual_max)
{
    ANN(axis);
    // A secondary value sits where its parent value sits in the parent's visible range.
    if (axis->role == DVZ_AXIS_ROLE_SECONDARY)
    {
        const DvzAxis* parent = NULL;
        double x = 0.0, pmin = 0.0, pmax = 0.0;
        if (!_axis_secondary_to_parent(axis, value, &parent, &x) ||
            !_axis_visible_domain(parent, &pmin, &pmax))
            return -INFINITY;
        return _axis_scaled_data_to_visual(parent, x, pmin, pmax, visual_min, visual_max);
    }
    if (_axis_domain_scale(axis) == NULL)
        return _axis_data_to_visual(value, min, max, visual_min, visual_max);
    return _axis_data_to_visual(
        _axis_domain_forward(axis, value),
        _axis_domain_forward(axis, min),
        _axis_domain_forward(axis, max), visual_min, visual_max);
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether dvz_panel_set_domain() would accept a domain, without changing the panel.
 *
 * Each dimension is checked on its own (finite and non-empty, the scale and the projection,
 * including the POLAR r_origin guard), so two dimensions can be validated before either is set.
 *
 * @param panel the panel
 * @param dim axis dimension
 * @param min data minimum
 * @param max data maximum
 * @return whether the domain is accepted
 */
bool _panel_domain_settable(DvzPanel* panel, DvzDim dim, double min, double max)
{
    DvzAxis* axis = _panel_axis_slot(panel, dim);
    if (axis == NULL || !isfinite(min) || !isfinite(max) || fabs(max - min) <= AXIS_EPS)
        return false;
    // A log axis domain must be positive (Matplotlib ignores non-positive log limits).
    if (!_panel_scale_domain_valid(panel, dim, min, max))
    {
        log_error("a log axis domain needs positive endpoints");
        return false;
    }
    return _panel_coord_domain_valid(panel, dim, min, max);
}


static int _panel_set_domain(DvzPanel* panel, DvzDim dim, double min, double max, bool clear_fit)
{
    DvzAxis* axis = _panel_axis_slot(panel, dim);
    if (!_panel_domain_settable(panel, dim, min, max))
        return -1;
    (void)clear_fit;
    if (dim == DVZ_DIM_X)
    {
        panel->view2d_domain_x = (DvzDataDomain){.min = min, .max = max};
        panel->view2d_domain_x_set = true;
    }
    else if (dim == DVZ_DIM_Y)
    {
        panel->view2d_domain_y = (DvzDataDomain){.min = min, .max = max};
        panel->view2d_domain_y_set = true;
    }
    _axis_init(axis, panel, dim);
    panel->pan_reserve = (DvzPanReserve){0};
    _scene_grid_align_domain_edited(panel);
    axis->domain = (DvzDataDomain){.min = min, .max = max};
    axis->domain_set = true;
    axis->tick_lstep = 0.0;
    axis->tick_cache_valid = false;
    axis->dirty = true;
    axis->version++;
    _scene_panel_view_dirty(panel);
    return 0;
}


/**
 * Set a panel data domain for one axis dimension.
 *
 * @param panel the panel
 * @param dim axis dimension
 * @param min data minimum
 * @param max data maximum
 * @return 0 on success, -1 on validation error
 */
DvzResult dvz_panel_set_domain(DvzPanel* panel, DvzDim dim, double min, double max)
{
    return _panel_set_domain(panel, dim, min, max, false);
}


/**
 * Return the current visible data domain for one panel dimension.
 *
 * @param panel the panel
 * @param dim axis dimension
 * @param out_min output visible data minimum
 * @param out_max output visible data maximum
 * @return whether the visible domain was written
 */
bool dvz_panel_visible_domain(DvzPanel* panel, DvzDim dim, double* out_min, double* out_max)
{
    DvzAxis* axis = _panel_axis_slot(panel, dim);
    if (axis == NULL || out_min == NULL || out_max == NULL)
        return false;
    // A projected panel has no per-axis visible interval: the view is a rotated sector.
    if (_panel_projected(panel))
        return false;
    _axis_init(axis, panel, dim);
    return _axis_visible_domain(axis, out_min, out_max);
}


/**
 * Return a panel-owned axis, creating its derived primitive visuals on first use.
 *
 * @param panel the panel
 * @param dim axis dimension
 * @return the panel-owned axis, or NULL
 */
DvzAxis* dvz_panel_axis(DvzPanel* panel, DvzDim dim)
{
    DvzAxis* axis = _panel_axis_slot(panel, dim);
    if (axis == NULL || panel->figure == NULL || panel->figure->scene == NULL)
        return NULL;
    if (panel->axes3d != NULL)
    {
        log_error("dvz_panel_axis: the panel has 3D axes; a panel has 2D or 3D axes, not both");
        return NULL;
    }
    // A-7: on a projected panel the Cartesian axis is kept and styleable but not drawn; it
    // draws again once the projection is cleared.
    const bool projected = _panel_projected(panel);
    _axis_init(axis, panel, dim);
    if (axis->visual == NULL)
    {
        axis->visual = _axis_guide_path(panel, DVZ_GENERATED_VISUAL_AXIS_MARKS);
        if (axis->visual == NULL)
            return NULL;
    }
    if (axis->grid_visual == NULL)
    {
        axis->grid_visual = _axis_guide_path(panel, DVZ_GENERATED_VISUAL_AXIS_GRID);
        if (axis->grid_visual == NULL)
            return NULL;
    }
    if (!_axis_ensure_mark_visuals(axis))
        return NULL;
    if (projected)
    {
        panel->coord_axes_saved[dim] = true;
        axis->enabled = false;
        _axis_hide_guides(axis);
        _axis_hide_text(axis);
        _axis_mark_dirty(axis);
        return axis;
    }
    // Retrieving an already enabled axis does not change the authored layout.
    if (!axis->enabled)
        panel->pan_reserve = (DvzPanReserve){0};
    axis->enabled = true;
    _axis_mark_view_dirty(axis);
    return axis;
}


/**
 * Return the default 2D panel axes descriptor.
 *
 * @return default 2D axes descriptor
 */
DvzPanelAxes2DDesc dvz_panel_axes_2d_desc(void)
{
    return (DvzPanelAxes2DDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzPanelAxes2DDesc),
        .x_label = NULL,
        .y_label = NULL,
    };
}


/**
 * Apply common 2D axes defaults to a panel-owned X/Y axis pair.
 *
 * @param panel the panel
 * @param desc axes descriptor, or NULL for defaults
 * @return whether the axes were updated
 */
DvzResult dvz_panel_set_axes_2d(DvzPanel* panel, const DvzPanelAxes2DDesc* desc)
{
    if (panel == NULL)
        return DVZ_ERROR;
    DvzPanelAxes2DDesc resolved = desc != NULL ? *desc : dvz_panel_axes_2d_desc();
    if (!_panel_axes_2d_desc_validate(&resolved))
        return DVZ_ERROR;

    DvzAxis* x_axis = dvz_panel_axis(panel, DVZ_DIM_X);
    DvzAxis* y_axis = dvz_panel_axis(panel, DVZ_DIM_Y);
    if (x_axis == NULL || y_axis == NULL)
        return DVZ_ERROR;

    DvzAxisTickPolicy tick_policy = _axis_default_tick_policy();
    DvzAxisStyle x_style = _axis_default_style();
    DvzAxisStyle y_style = _axis_default_style();
    x_style.show_grid = true;
    y_style.show_grid = true;

    if (dvz_axis_set_tick_policy(x_axis, &tick_policy) != DVZ_OK)
        return DVZ_ERROR;
    if (dvz_axis_set_tick_policy(y_axis, &tick_policy) != DVZ_OK)
        return DVZ_ERROR;
    if (dvz_axis_set_style(x_axis, &x_style) != DVZ_OK)
        return DVZ_ERROR;
    if (dvz_axis_set_style(y_axis, &y_style) != DVZ_OK)
        return DVZ_ERROR;
    if (dvz_axis_set_label(x_axis, resolved.x_label) != DVZ_OK)
        return DVZ_ERROR;
    if (dvz_axis_set_label(y_axis, resolved.y_label) != DVZ_OK)
        return DVZ_ERROR;
    if (dvz_axis_set_visible(x_axis, true) != DVZ_OK)
        return DVZ_ERROR;
    return dvz_axis_set_visible(y_axis, true);
}


/**
 * Return the default axis tick policy.
 *
 * @return default axis tick policy
 */
DvzAxisTickPolicy dvz_axis_tick_policy(void)
{
    return _axis_default_tick_policy();
}


/**
 * Return the default axis line and text style.
 *
 * @return default axis style
 */
DvzAxisStyle dvz_axis_style(void)
{
    return _axis_default_style();
}



/**
 * Show or hide one panel-owned axis.
 *
 * @param axis the axis
 * @param visible whether the axis is visible
 * @return whether the axis was updated
 */
DvzResult dvz_axis_set_visible(DvzAxis* axis, bool visible)
{
    if (axis == NULL)
        return DVZ_ERROR;
    // While the panel is projected its Cartesian axes stay hidden; the request is kept and
    // applied when the projection is cleared (A-7).
    if (_panel_projected(axis->panel) && &axis->panel->axes[(uint32_t)axis->dim] == axis)
    {
        axis->panel->coord_axes_saved[(uint32_t)axis->dim] = visible;
        return DVZ_OK;
    }
    axis->enabled = visible;
    if (!visible)
        _axis_hide_guides(axis);
    if (!visible)
        _axis_hide_text(axis);
    _axis_mark_dirty(axis);
    return DVZ_OK;
}
/**
 * Enable or disable grid lines for one panel-owned axis.
 *
 * @param axis the axis
 * @param visible whether grid lines are visible
 * @return whether the axis was updated
 */
DvzResult dvz_axis_set_grid(DvzAxis* axis, bool visible)
{
    if (axis == NULL)
        return DVZ_ERROR;
    axis->style.show_grid = visible;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}



/**
 * Set the label stored on one panel-owned axis.
 *
 * @param axis the axis
 * @param label label string, or NULL to clear
 * @return whether the axis was updated
 */
DvzResult dvz_axis_set_label(DvzAxis* axis, const char* label)
{
    if (axis == NULL)
        return DVZ_ERROR;
    dvz_strlcpy(axis->label, label != NULL ? label : "", sizeof(axis->label));
    _axis_mark_dirty(axis);
    return DVZ_OK;
}



/**
 * Set the tick policy for one panel-owned axis.
 *
 * @param axis the axis
 * @param policy tick policy, or NULL for defaults
 * @return whether the axis was updated
 */
DvzResult dvz_axis_set_label_markup(DvzAxis* axis, DvzTextMarkup markup)
{
    if (axis == NULL || (uint32_t)markup > DVZ_TEXT_MARKUP_MATHTEXT)
    {
        log_error("unknown axis label markup %u", (uint32_t)markup);
        return DVZ_ERROR;
    }
    if (axis->label_markup == (uint32_t)markup)
        return DVZ_OK;
    axis->label_markup = (uint32_t)markup;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}



/**
 * Set the physical along-span position of one axis label.
 *
 * @param axis the axis
 * @param position the requested position
 * @return DVZ_OK on success, DVZ_ERROR for invalid arguments
 */
DvzResult dvz_axis_set_label_position(DvzAxis* axis, DvzGuideLabelPosition position)
{
    if (axis == NULL || (uint32_t)position > DVZ_GUIDE_LABEL_POSITION_END)
        return DVZ_ERROR;
    if (axis->label_position == position)
        return DVZ_OK;
    axis->label_position = position;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}



/**
 * Read the physical along-span position of one axis label.
 *
 * @param axis the axis
 * @param out_position output position
 * @return DVZ_OK on success, DVZ_ERROR for null arguments
 */
DvzResult dvz_axis_get_label_position(const DvzAxis* axis, DvzGuideLabelPosition* out_position)
{
    if (axis == NULL || out_position == NULL)
        return DVZ_ERROR;
    *out_position = axis->label_position;
    return DVZ_OK;
}



DvzResult dvz_axis_set_tick_policy(DvzAxis* axis, const DvzAxisTickPolicy* policy)
{
    if (axis == NULL)
        return DVZ_ERROR;
    DvzAxisTickPolicy resolved = {0};
    if (!_axis_tick_policy_resolve(policy, &resolved))
        return DVZ_ERROR;
    const bool committed = resolved.major_locator != DVZ_AXIS_MAJOR_LOCATOR_NICE ||
                           resolved.label_format != DVZ_AXIS_LABEL_FORMAT_DEFAULT;
    if (resolved.major_locator == DVZ_AXIS_MAJOR_LOCATOR_MAXN_INTEGER_V1 &&
        !_axis_maxn_axis_supported(axis))
    {
        log_error("axis.maxn_unsupported: MAXN_INTEGER_V1 needs a primary linear 2D axis without "
                  "explicit or minor ticks, units, datetime or calendar authority");
        return DVZ_ERROR;
    }
    if (committed && !_axis_maxn_axis_supported(axis))
    {
        log_error("axis.committed_unsupported: MULTIPLE_V1 and label formats need a primary "
                  "linear 2D axis without explicit ticks, units, datetime or calendar authority");
        return DVZ_ERROR;
    }
    const bool was_committed = _axis_committed_mode(axis);
    axis->tick_policy = resolved;
    if (was_committed || committed)
        _axis_maxn_reset(axis);
    axis->tick_lstep = 0.0;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}


/**
 * Set explicit tick positions and optional labels for one panel-owned axis.
 *
 * @param axis the axis
 * @param ticks explicit tick descriptor
 * @return whether the explicit ticks were stored
 */
DvzResult dvz_axis_set_ticks(DvzAxis* axis, const DvzAxisTicks* ticks)
{
    if (axis == NULL || axis->calendar_enabled || !_axis_ticks_validate(ticks))
        return DVZ_ERROR;
    if (_axis_committed_mode(axis))
    {
        log_error("axis.maxn_explicit: explicit ticks are refused on an axis with a committed "
                  "locator or label format");
        return DVZ_ERROR;
    }

    axis->explicit_ticks_enabled = true;
    axis->explicit_tick_labels_set = ticks->labels != NULL;
    axis->explicit_tick_count = ticks->count;
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        axis->explicit_ticks[i] = ticks->values[i];
        axis->explicit_tick_labels[i][0] = '\0';
        if (ticks->labels != NULL && ticks->labels[i] != NULL)
        {
            dvz_strlcpy(
                axis->explicit_tick_labels[i], ticks->labels[i],
                sizeof(axis->explicit_tick_labels[i]));
        }
    }
    for (uint32_t i = ticks->count; i < DVZ_SCENE_MAX_AXIS_TICKS; i++)
    {
        axis->explicit_ticks[i] = 0.0;
        axis->explicit_tick_labels[i][0] = '\0';
    }
    axis->tick_lstep = 0.0;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}


/**
 * Clear explicit tick positions and labels for one panel-owned axis.
 *
 * @param axis the axis
 * @return whether the axis was updated
 */
DvzResult dvz_axis_clear_ticks(DvzAxis* axis)
{
    if (axis == NULL)
        return DVZ_ERROR;
    axis->explicit_ticks_enabled = false;
    axis->explicit_tick_labels_set = false;
    axis->explicit_tick_count = 0;
    for (uint32_t i = 0; i < DVZ_SCENE_MAX_AXIS_TICKS; i++)
    {
        axis->explicit_ticks[i] = 0.0;
        axis->explicit_tick_labels[i][0] = '\0';
    }
    axis->tick_lstep = 0.0;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}



/**
 * Set fixed minor tick positions for one panel-owned axis.
 *
 * @param axis the axis
 * @param ticks fixed minor tick descriptor, or NULL to clear
 * @return whether the minor ticks were stored
 */
DvzResult dvz_axis_set_minor_ticks(DvzAxis* axis, const DvzAxisTicks* ticks)
{
    if (axis == NULL)
        return DVZ_ERROR;
    if (ticks != NULL)
    {
        if (!DVZ_STRUCT_VALID(ticks, DvzAxisTicks, DVZ_AXIS_TICKS_KNOWN_FLAGS))
        {
            log_error("invalid DvzAxisTicks ABI prologue");
            return DVZ_ERROR;
        }
        if (axis->calendar_enabled && ticks->count > 0)
            return DVZ_CALENDAR_UNSUPPORTED;
        if (_axis_committed_mode(axis) && ticks->count > 0)
        {
            log_error("axis.maxn_minor: minor ticks are refused on a MAXN_INTEGER_V1 axis");
            return DVZ_ERROR;
        }
        if (ticks->count > DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS ||
            (ticks->count > 0 && ticks->values == NULL) || ticks->labels != NULL)
        {
            log_error("minor ticks take at most %u values and no labels",
                      DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS);
            return DVZ_ERROR;
        }
        for (uint32_t i = 0; i < ticks->count; i++)
        {
            if (!isfinite(ticks->values[i]))
            {
                log_error("minor tick %u is not finite", i);
                return DVZ_ERROR;
            }
        }
    }
    uint32_t count = ticks != NULL ? ticks->count : 0;
    axis->explicit_minor_enabled = count > 0;
    axis->explicit_minor_count = count;
    for (uint32_t i = 0; i < DVZ_SCENE_MAX_AXIS_SCALE_MINOR_TICKS; i++)
        axis->explicit_minor_ticks[i] = i < count ? ticks->values[i] : 0.0;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}



/**
 * Resolve the minor ticks of one panel-owned axis for its current visible domain.
 *
 * @param axis the axis
 * @param out minor tick state, with struct_size set by the caller
 * @return whether the state was filled
 */
DvzResult dvz_axis_minor_tick_state(DvzAxis* axis, DvzAxisMinorTickState* out)
{
    if (axis == NULL || out == NULL)
        return DVZ_ERROR;
    // Callers before the values array keep the counts only.
    const uint32_t size_v1 = (uint32_t)offsetof(DvzAxisMinorTickState, values);
    const bool with_values = out->struct_size >= sizeof(DvzAxisMinorTickState);
    if (out->struct_size != size_v1 && !with_values)
    {
        log_error("invalid DvzAxisMinorTickState struct_size %u", out->struct_size);
        return DVZ_ERROR;
    }
    // Same computation as the next frame: panel domain, scale and pan/zoom state.
    _axis_compute_ticks(axis);
    const bool resolved = axis->minor_ticks_resolved;
    out->struct_size = with_values ? (uint32_t)sizeof(DvzAxisMinorTickState) : size_v1;
    out->status = axis->minor_status;
    out->resolved = resolved ? 1u : 0u;
    out->count = resolved ? axis->minor_tick_count : 0u;
    out->requested = resolved ? axis->minor_requested : 0u;
    out->capacity = DVZ_AXIS_MAX_MINOR_TICKS;
    if (with_values)
    {
        memset(out->values, 0, sizeof(out->values));
        for (uint32_t i = 0; i < out->count && i < DVZ_AXIS_MAX_MINOR_TICKS; i++)
            out->values[i] = axis->minor_ticks[i];
    }
    return DVZ_OK;
}



/**
 * Copy the major ticks one axis committed at its last regeneration.
 *
 * @param axis the axis
 * @param out major tick state, with struct_size set by the caller
 * @return whether the state was filled
 */
DvzResult dvz_axis_major_tick_state(const DvzAxis* axis, DvzAxisMajorTickState* out)
{
    if (axis == NULL || out == NULL)
        return DVZ_ERROR;
    if (out->struct_size != sizeof(DvzAxisMajorTickState) || out->flags != 0)
    {
        log_error("invalid DvzAxisMajorTickState struct_size %u", out->struct_size);
        return DVZ_ERROR;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(DvzAxisMajorTickState);
    out->locator = axis->tick_policy.major_locator;
    if (!_axis_committed_mode(axis))
    {
        out->status = DVZ_AXIS_MAJOR_STATUS_NOT_APPLICABLE;
        return DVZ_OK;
    }
    out->status = axis->maxn_status;
    out->reason = axis->maxn_reason;
    out->generation = axis->maxn_generation;
    if (axis->maxn_status == DVZ_AXIS_MAJOR_STATUS_OK)
    {
        out->count = axis->maxn_count;
        memcpy(out->values, axis->maxn_values, sizeof(out->values));
        memcpy(out->labels, axis->maxn_labels, sizeof(out->labels));
    }
    return DVZ_OK;
}



DvzAxisMirrorDesc dvz_axis_mirror_desc(void)
{
    return (DvzAxisMirrorDesc){DVZ_STRUCT_INIT_FIELDS(DvzAxisMirrorDesc), .parts = 0};
}



/**
 * Draw parts of a primary 2D axis on the opposite side of its plot.
 *
 * @param axis a primary axis
 * @param desc the descriptor, or NULL for none
 * @return whether the mirror was set
 */
DvzResult dvz_axis_set_mirror(DvzAxis* axis, const DvzAxisMirrorDesc* desc)
{
    if (axis == NULL)
        return DVZ_ERROR;
    uint32_t parts = 0;
    if (desc != NULL)
    {
        if (!DVZ_STRUCT_VALID(desc, DvzAxisMirrorDesc, DVZ_AXIS_MIRROR_DESC_KNOWN_FLAGS) ||
            (desc->parts & ~DVZ_AXIS_MIRROR_KNOWN_PARTS) != 0)
        {
            log_error("invalid DvzAxisMirrorDesc");
            return DVZ_ERROR;
        }
        parts = desc->parts;
    }
    if (parts != 0)
    {
        if (axis->role != 0)
        {
            log_error("axis.mirror_role: only a primary axis can mirror its marks");
            return DVZ_ERROR;
        }
        if (axis->panel == NULL || axis->panel->axes3d != NULL ||
            axis->panel->polar_axes != NULL || !_axis_dim_supported(axis->dim))
        {
            log_error("axis.projected_unsupported: mirror marks need a 2D Cartesian panel");
            return DVZ_ERROR;
        }
        if (_scene_panel_axis_on_side(axis->panel, _axis_opposite_side(axis)) != NULL)
        {
            log_error("axis.mirror_side_occupied: another axis holds the opposite side");
            return DVZ_ERROR;
        }
    }
    axis->mirror_parts = parts;
    _axis_mark_dirty(axis);
    if (axis->panel != NULL)
        _scene_panel_refresh_axis_reserve(axis->panel);
    return DVZ_OK;
}



/**
 * Set the line and text style for one panel-owned axis.
 *
 * @param axis the axis
 * @param style axis style, or NULL for defaults
 * @return whether the axis was updated
 */
DvzResult dvz_axis_set_style(DvzAxis* axis, const DvzAxisStyle* style)
{
    if (axis == NULL)
        return DVZ_ERROR;
    DvzAxisStyle resolved = {0};
    if (!_axis_style_resolve(style, axis->dim, &resolved))
        return DVZ_ERROR;
    axis->style = resolved;
    // Mark roles whose dash differs get their own guide path visual.
    if (axis->visual != NULL && !_axis_ensure_mark_visuals(axis))
        return DVZ_ERROR;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}


/**
 * Set plot-area margins for one panel-owned axis.
 *
 * @param axis the axis
 * @param left left margin
 * @param right right margin
 * @param bottom bottom margin
 * @param top top margin
 * @return whether the margins were updated
 */
DvzResult dvz_axis_set_plot_margins(
    DvzAxis* axis, float left, float right, float bottom, float top)
{
    if (axis == NULL)
        return DVZ_ERROR;
    if (!isfinite(left) || !isfinite(right) || !isfinite(bottom) || !isfinite(top) ||
        left < 0.0f || right < 0.0f || bottom < 0.0f || top < 0.0f ||
        left + right >= 2.0f || bottom + top >= 2.0f)
        return DVZ_ERROR;
    axis->style.plot_margin_left = left;
    axis->style.plot_margin_right = right;
    axis->style.plot_margin_bottom = bottom;
    axis->style.plot_margin_top = top;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}


/**
 * Attach numeric units to one panel-owned axis.
 *
 * @param axis the axis
 * @param units units object, or NULL to restore plain numeric formatting
 * @return whether the axis was updated
 */
DvzResult dvz_axis_set_units(DvzAxis* axis, DvzUnits* units)
{
    if (axis != NULL && axis->calendar_enabled && units != NULL)
        return DVZ_CALENDAR_UNSUPPORTED;
    if (axis == NULL)
        return DVZ_ERROR;
    if (units != NULL)
    {
        DvzScene* scene =
            axis->panel != NULL && axis->panel->figure != NULL ? axis->panel->figure->scene : NULL;
        if (units->scene != scene || units->ladder == NULL)
            return DVZ_ERROR;
    }
    axis->units = units;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}


/**
 * Attach an absolute datetime formatter to one panel-owned axis.
 *
 * @param axis the axis
 * @param format datetime format, or NULL to restore numeric/unit formatting
 * @return whether the axis was updated
 */
DvzResult dvz_axis_set_datetime(DvzAxis* axis, DvzDateTimeFormat* format)
{
    if (axis != NULL && axis->calendar_enabled && format != NULL)
        return DVZ_CALENDAR_UNSUPPORTED;
    if (axis == NULL)
        return DVZ_ERROR;
    if (format != NULL)
    {
        DvzScene* scene =
            axis->panel != NULL && axis->panel->figure != NULL ? axis->panel->figure->scene : NULL;
        if (format->scene != scene)
            return DVZ_ERROR;
    }
    axis->datetime_format = format;
    axis->tick_lstep = 0.0;
    axis->tick_cache_valid = false;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}


/**
 * Map compact axis data coordinates to absolute UTC timestamps.
 *
 * @param axis the axis
 * @param data0 first data coordinate
 * @param data1 second data coordinate
 * @param t0 timestamp corresponding to data0
 * @param t1 timestamp corresponding to data1
 * @return whether the mapping was updated
 */
DvzResult dvz_axis_set_datetime_range(
    DvzAxis* axis, double data0, double data1, DvzTimestamp t0, DvzTimestamp t1)
{
    if (axis == NULL || !isfinite(data0) || !isfinite(data1) ||
        fabs(data1 - data0) <= AXIS_EPS || t0 == t1)
        return DVZ_ERROR;
    axis->datetime_data0 = data0;
    axis->datetime_data1 = data1;
    axis->datetime_t0 = t0;
    axis->datetime_t1 = t1;
    axis->datetime_range_set = true;
    axis->tick_lstep = 0.0;
    axis->tick_cache_valid = false;
    _axis_mark_dirty(axis);
    return DVZ_OK;
}
