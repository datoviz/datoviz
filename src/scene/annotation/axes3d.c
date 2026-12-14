/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene 3D axes                                                                                */
/*************************************************************************************************/

/*
 * Panel-owned 3D axes (ARCH-3D-1 stage 3D-3). Each prepared frame reads the panel's draw matrices
 * (camera and arcball) and plot viewport, runs the axes3d_far_panes_v1 selection rule, and:
 *
 * - rebuilds the panes and grids (DATA space, opaque phase below the data, depth test off) only
 *   when the geometry key changes (far sides, limits, tick values, style);
 * - rebuilds the axis lines, ticks and labels (panel pixels, overlay phase after the data and
 *   the WBOIT resolve) on every camera, viewport or scale change.
 *
 * Guides are not queryable: generated roles are skipped by query execution.
 */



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
#include "_scale_ticks.h"
#include "_scene.h"
#include "annotation/text_internal.h"
#include "annotation/text_visual_bridge.h"
#include "axes3d_internal.h"
#include "axis_labels_internal.h"
#include "core/generated_visual_policy.h"
#include "core/panel_layout_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "prepare_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_AXES3D_STYLE_KNOWN_FLAGS        0u
#define DVZ_AXIS_TICK_POLICY_3D_KNOWN_FLAGS 0u
#define DVZ_AXIS_TICKS_3D_KNOWN_FLAGS       0u
#define DVZ_AXES3D_CHAR_WIDTH               0.58f /* advance / size when text cannot be measured */
#define DVZ_AXES3D_TEXT_MAX                 (3u * (DVZ_AXES3D_MAX_TICKS + 2u))
#define DVZ_AXES3D_SEGMENT_MAX              (3u * (DVZ_AXES3D_MAX_TICKS + 1u))
#define DVZ_AXES3D_GRID_MAX                 (6u * DVZ_AXES3D_MAX_TICKS)



/*************************************************************************************************/
/*  Defaults                                                                                     */
/*************************************************************************************************/

/**
 * Return the default 3D axes style (the Matplotlib-like prototype style).
 *
 * @return the default style
 */
DvzAxes3DStyle dvz_axes3d_style(void)
{
    DvzAxes3DStyle style = {
        DVZ_STRUCT_INIT_FIELDS(DvzAxes3DStyle),
        .pane_color =
            {
                {229, 231, 236, 255},
                {222, 225, 231, 255},
                {236, 237, 240, 255},
            },
        .grid_color = {190, 190, 198, 255},
        .axis_color = {40, 40, 48, 255},
        .grid_width_px = 1.0f,
        .axis_width_px = 1.4f,
        .tick_length_px = 6.0f,
        .tick_width_px = 1.2f,
        .tick_label_size_px = 13.0f,
        .tick_label_gap_px = 4.0f,
        .axis_label_size_px = 16.0f,
        .axis_label_gap_px = 8.0f,
        .grid_dash = {0},
    };
    style.grid_dash.cap = DVZ_SEGMENT_CAP_BUTT;
    return style;
}



static DvzAxisTickPolicy _axes3d_default_tick_policy(void)
{
    return (DvzAxisTickPolicy){
        DVZ_STRUCT_INIT_FIELDS(DvzAxisTickPolicy),
        .target_count = DVZ_AXES3D_TICK_TARGET_MAX,
        .min_pixel_spacing = (float)DVZ_AXES3D_PX_PER_TICK,
    };
}



/*************************************************************************************************/
/*  Ticks                                                                                        */
/*************************************************************************************************/

/**
 * Return the camera-dependent tick target of one axis.
 *
 * `floor(length / min_pixel_spacing)` clamped to [2, target_count]: the default policy (6, 45 px)
 * is the rule's `int(clamp(length / 45, 2, 6))`.
 *
 * @param policy the tick policy
 * @param edge_length_px projected tick-edge length
 * @return the tick target
 */
uint32_t _axes3d_tick_target(const DvzAxisTickPolicy* policy, double edge_length_px)
{
    ANN(policy);
    double spacing = policy->min_pixel_spacing > 0.0f ? (double)policy->min_pixel_spacing
                                                      : DVZ_AXES3D_PX_PER_TICK;
    uint32_t hi = policy->target_count >= DVZ_AXES3D_TICK_TARGET_MIN ? policy->target_count
                                                                     : DVZ_AXES3D_TICK_TARGET_MIN;
    if (hi > DVZ_AXES3D_MAX_TICKS)
        hi = DVZ_AXES3D_MAX_TICKS;
    double raw = isfinite(edge_length_px) ? edge_length_px / spacing : 0.0;
    if (raw < (double)DVZ_AXES3D_TICK_TARGET_MIN)
        return DVZ_AXES3D_TICK_TARGET_MIN;
    if (raw > (double)hi)
        return hi;
    return (uint32_t)floor(raw);
}



/**
 * Compute linear ticks inside [lo, hi] with the 2D step ladder.
 *
 * The step is the 2D generator's `nice(range / (target - 1))`. Values are multiples of the step
 * inside the limits; a value within 1e-9 steps of zero is snapped to zero. When fewer than two
 * multiples fit, the target is raised until two do.
 *
 * @param lo lower limit
 * @param hi upper limit
 * @param target the tick target
 * @param out output ticks (values only)
 */
void _axes3d_auto_ticks(double lo, double hi, uint32_t target, DvzAxes3DTicks* out)
{
    ANN(out);
    out->count = 0;
    double range = hi - lo;
    if (!(range > 0.0) || !isfinite(range) || target < 2)
        return;
    // A rounded step can leave fewer than two multiples inside the limits (range 2.5, target 2:
    // step 2); raise the target until two ticks fit.
    for (uint32_t t = target; t <= DVZ_AXES3D_MAX_TICKS; t++)
    {
        double step = _scene_nice_number(range / (double)(t - 1), true);
        if (!(step > 0.0) || !isfinite(step))
            return;
        double first = ceil(lo / step - 1e-9) * step;
        out->count = 0;
        for (uint32_t k = 0; k < DVZ_AXES3D_MAX_TICKS; k++)
        {
            double value = first + (double)k * step;
            if (value > hi + 1e-9 * step)
                break;
            if (fabs(value) < 1e-9 * step)
                value = 0.0;
            out->values[out->count++] = value;
        }
        if (out->count >= 2)
            return;
    }
}



/**
 * Resolve the ticks and labels of one axis for one frame.
 *
 * @param axes the 3D axes
 * @param dim the axis
 * @param target the tick target
 */
static void _axes3d_resolve_ticks(DvzAxes3D* axes, uint32_t dim, uint32_t target)
{
    ANN(axes);
    DvzAxes3DTicks* ticks = &axes->ticks[dim];
    const double lo = axes->input.limits[dim][0];
    const double hi = axes->input.limits[dim][1];
    ticks->offset_label[0] = '\0';
    if (axes->explicit_ticks[dim])
    {
        ticks->count = 0;
        for (uint32_t i = 0; i < axes->explicit_count[dim]; i++)
        {
            double value = axes->explicit_values[dim][i];
            if (!(value >= lo && value <= hi))
                continue;
            uint32_t k = ticks->count++;
            ticks->values[k] = value;
            if (axes->explicit_labels[dim])
                dvz_strlcpy(ticks->labels[k], axes->explicit_text[dim][i], DVZ_AXES3D_LABEL_SIZE);
        }
        if (axes->explicit_labels[dim])
            return;
    }
    else
    {
        _axes3d_auto_ticks(lo, hi, target, ticks);
    }

    DvzAxisLabelPlan* plan = (DvzAxisLabelPlan*)dvz_calloc(1, sizeof(DvzAxisLabelPlan));
    bool planned = plan != NULL && axes->label_axis != NULL &&
                   _axis_label_plan(axes->label_axis, ticks->values, ticks->count, lo, hi, plan);
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        if (planned)
            dvz_strlcpy(ticks->labels[i], plan->tick_labels[i], DVZ_AXES3D_LABEL_SIZE);
        else
            dvz_snprintf(ticks->labels[i], DVZ_AXES3D_LABEL_SIZE, "%g", ticks->values[i]);
    }
    if (planned && plan->has_offset_label)
        dvz_strlcpy(ticks->offset_label, plan->offset_label, DVZ_AXES3D_LABEL_SIZE);
    dvz_free(plan);
}



/*************************************************************************************************/
/*  Visuals                                                                                      */
/*************************************************************************************************/

static DvzVisual* _axes3d_attach(DvzPanel* panel, DvzVisual* visual, DvzGeneratedVisualRole role)
{
    ANN(panel);
    if (visual == NULL)
        return NULL;
    DvzGeneratedVisualPolicy policy = _scene_generated_visual_policy(role);
    if (_scene_generated_visual_apply_defaults(visual, &policy, 255) != 0)
        return NULL;
    visual->visible = false;
    if (_scene_panel_add_generated_visual(panel, visual, role, 0) != 0)
        return NULL;
    return visual;
}



static bool _axes3d_create_visuals(DvzAxes3D* axes)
{
    ANN(axes);
    DvzPanel* panel = axes->panel;
    DvzScene* scene = panel->figure->scene;

    axes->pane = _axes3d_attach(
        panel, dvz_primitive(scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0),
        DVZ_GENERATED_VISUAL_AXES3D_PANE);
    if (axes->pane == NULL)
        return false;

    DvzVisual* grid = dvz_path(scene, 0);
    if (grid == NULL || dvz_path_set_line_mode(grid, DVZ_PATH_LINE_STROKED) != DVZ_OK ||
        dvz_path_set_caps(grid, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) != DVZ_OK)
        return false;
    axes->grid = _axes3d_attach(panel, grid, DVZ_GENERATED_VISUAL_AXES3D_GRID);
    if (axes->grid == NULL)
        return false;

    DvzVisual* lines = dvz_segment(scene, 0);
    if (lines == NULL ||
        dvz_segment_set_caps(lines, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_BUTT) != DVZ_OK)
        return false;
    axes->lines = _axes3d_attach(panel, lines, DVZ_GENERATED_VISUAL_AXES3D_LINE);
    if (axes->lines == NULL)
        return false;

    axes->text = _axes3d_attach(
        panel, _scene_adornment_text_visual(scene, DVZ_TEXT_RENDERER_MSDF_ATLAS),
        DVZ_GENERATED_VISUAL_AXES3D_TEXT);
    return axes->text != NULL;
}



static void _axes3d_show(DvzVisual* visual, bool visible)
{
    if (visual != NULL && visual->visible != visible)
        dvz_visual_set_visible(visual, visible);
}



/** Hide or show the text visual; hiding also hides its realized glyph and formula visuals, as
 * 2D axes do. */
static void _axes3d_show_text(DvzAxes3D* axes, bool visible)
{
    ANN(axes);
    _axes3d_show(axes->text, visible);
    if (!visible && axes->text != NULL)
        _text_visual_hide_glyphs(axes->text);
}



static void _axes3d_hide_all(DvzAxes3D* axes)
{
    ANN(axes);
    _axes3d_show(axes->pane, false);
    _axes3d_show(axes->grid, false);
    _axes3d_show(axes->lines, false);
    _axes3d_show_text(axes, false);
    axes->key_valid = false;
}



static void _axes3d_mark_dirty(DvzAxes3D* axes)
{
    ANN(axes);
    axes->dirty = true;
    if (axes->panel != NULL)
        _scene_notify_request_frame(axes->panel->figure);
}



/*************************************************************************************************/
/*  Panel lifecycle                                                                              */
/*************************************************************************************************/

/**
 * Release the 3D axes and DATA box of a panel being reset.
 *
 * The generated visuals are scene-owned and stay with the scene, as for 2D axes.
 *
 * @param panel the panel
 */
void _scene_panel_axes3d_release(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    if (panel->axes3d != NULL)
    {
        dvz_free(panel->axes3d->label_axis);
        dvz_free(panel->axes3d);
        panel->axes3d = NULL;
    }
    panel->has_data_box3d = false;
    memset(&panel->data_box3d, 0, sizeof(panel->data_box3d));
}



/**
 * Return whether a panel has 2D axes.
 *
 * @param panel the panel
 * @return whether an X or Y axis exists
 */
static bool _axes3d_panel_has_2d_axes(const DvzPanel* panel)
{
    ANN(panel);
    for (uint32_t d = 0; d < 2; d++)
    {
        if (panel->axes[d].panel != NULL || panel->extra_axes[d] != NULL)
            return true;
    }
    return false;
}



DvzAxes3D* dvz_panel_axes3d(DvzPanel* panel)
{
    if (panel == NULL || panel->figure == NULL || panel->figure->scene == NULL)
    {
        log_error("dvz_panel_axes3d: invalid panel");
        return NULL;
    }
    if (panel->axes3d != NULL)
        return panel->axes3d;
    if (panel->camera == NULL)
    {
        log_error("dvz_panel_axes3d: the panel has no 3D view");
        return NULL;
    }
    if (_axes3d_panel_has_2d_axes(panel))
    {
        log_error("dvz_panel_axes3d: the panel has 2D axes; a panel has 2D or 3D axes, not both");
        return NULL;
    }
    if (!panel->has_data_box3d)
    {
        log_error("dvz_panel_axes3d: the panel has no DATA box (dvz_panel_set_data_box3d)");
        return NULL;
    }
    if (panel->paint_order != DVZ_PANEL_PAINT_ORDER_PHASED)
    {
        log_error("dvz_panel_axes3d: 3D axes need the PHASED paint order");
        return NULL;
    }

    DvzAxes3D* axes = (DvzAxes3D*)dvz_calloc(1, sizeof(DvzAxes3D));
    if (axes == NULL)
        return NULL;
    axes->label_axis = (DvzAxis*)dvz_calloc(1, sizeof(DvzAxis));
    if (axes->label_axis == NULL)
    {
        dvz_free(axes);
        return NULL;
    }
    axes->panel = panel;
    axes->visible = true;
    axes->style = dvz_axes3d_style();
    for (uint32_t d = 0; d < 3; d++)
    {
        axes->parts[d] = DVZ_AXES3D_PARTS_ALL;
        axes->tick_policy[d] = _axes3d_default_tick_policy();
    }
    axes->dirty = true;

    // Attach the visuals; on failure detach what was attached and leave the panel unchanged.
    uint32_t visual_count = panel->visual_count;
    if (!_axes3d_create_visuals(axes))
    {
        while (panel->visual_count > visual_count)
            _scene_panel_remove_attach(panel, panel->visual_count - 1);
        dvz_free(axes->label_axis);
        dvz_free(axes);
        log_error("dvz_panel_axes3d: cannot create the 3D axes visuals");
        return NULL;
    }
    panel->axes3d = axes;
    _scene_notify_request_frame(panel->figure);
    return axes;
}



/*************************************************************************************************/
/*  Setters                                                                                      */
/*************************************************************************************************/

static bool _axes3d_dim_valid(const DvzAxes3D* axes, DvzDim dim, const char* where)
{
    if (axes == NULL)
    {
        log_error("%s: NULL axes", where);
        return false;
    }
    if ((uint32_t)dim > 2u)
    {
        log_error("%s: invalid dimension %d", where, (int)dim);
        return false;
    }
    return true;
}



DvzResult dvz_axes3d_set_visible(DvzAxes3D* axes, bool visible)
{
    if (axes == NULL)
        return DVZ_ERROR;
    if (axes->visible != visible)
    {
        axes->visible = visible;
        _axes3d_mark_dirty(axes);
    }
    return DVZ_OK;
}



DvzResult dvz_axes3d_set_parts(DvzAxes3D* axes, DvzDim dim, uint32_t parts)
{
    if (!_axes3d_dim_valid(axes, dim, "dvz_axes3d_set_parts"))
        return DVZ_ERROR;
    if ((parts & ~DVZ_AXES3D_PARTS_ALL) != 0)
    {
        log_error("dvz_axes3d_set_parts: unknown parts 0x%x", parts);
        return DVZ_ERROR;
    }
    if (axes->parts[dim] != parts)
    {
        axes->parts[dim] = parts;
        _axes3d_mark_dirty(axes);
    }
    return DVZ_OK;
}



DvzResult dvz_axes3d_set_label(DvzAxes3D* axes, DvzDim dim, const char* label)
{
    if (!_axes3d_dim_valid(axes, dim, "dvz_axes3d_set_label"))
        return DVZ_ERROR;
    if (label != NULL && strlen(label) >= DVZ_AXES3D_LABEL_SIZE)
    {
        log_error("dvz_axes3d_set_label: label exceeds 127 bytes");
        return DVZ_ERROR;
    }
    dvz_strlcpy(axes->labels[dim], label != NULL ? label : "", DVZ_AXES3D_LABEL_SIZE);
    _axes3d_mark_dirty(axes);
    return DVZ_OK;
}



DvzResult dvz_axes3d_set_label_markup(DvzAxes3D* axes, DvzDim dim, DvzTextMarkup markup)
{
    if (!_axes3d_dim_valid(axes, dim, "dvz_axes3d_set_label_markup"))
        return DVZ_ERROR;
    if ((uint32_t)markup > DVZ_TEXT_MARKUP_MATHTEXT)
    {
        log_error("dvz_axes3d_set_label_markup: unknown markup %u", (uint32_t)markup);
        return DVZ_ERROR;
    }
    if (axes->label_markup[dim] != (uint8_t)markup)
    {
        axes->label_markup[dim] = (uint8_t)markup;
        _axes3d_mark_dirty(axes);
    }
    return DVZ_OK;
}



DvzResult dvz_axes3d_set_tick_policy(DvzAxes3D* axes, DvzDim dim, const DvzAxisTickPolicy* policy)
{
    if (!_axes3d_dim_valid(axes, dim, "dvz_axes3d_set_tick_policy"))
        return DVZ_ERROR;
    DvzAxisTickPolicy resolved = _axes3d_default_tick_policy();
    if (policy != NULL)
    {
        // Callers built before major_locator (V3) or label_format (V4) was appended pass the
        // previous size.
        const bool v3 =
            policy->struct_size == (uint32_t)offsetof(DvzAxisTickPolicy, major_locator) &&
            !DVZ_STRUCT_UNKNOWN_FLAGS(policy, DVZ_AXIS_TICK_POLICY_3D_KNOWN_FLAGS);
        const bool v4 =
            policy->struct_size == (uint32_t)offsetof(DvzAxisTickPolicy, label_format) &&
            !DVZ_STRUCT_UNKNOWN_FLAGS(policy, DVZ_AXIS_TICK_POLICY_3D_KNOWN_FLAGS);
        const bool full =
            DVZ_STRUCT_VALID(policy, DvzAxisTickPolicy, DVZ_AXIS_TICK_POLICY_3D_KNOWN_FLAGS);
        if (((v4 || full) && policy->major_locator != DVZ_AXIS_MAJOR_LOCATOR_NICE) ||
            (full && (policy->label_format != DVZ_AXIS_LABEL_FORMAT_DEFAULT ||
                      policy->minor_locator == DVZ_AXIS_MINOR_LOCATOR_MULTIPLE)))
        {
            log_error("axis.maxn_unsupported: 3D axes take the NICE major locator and default "
                      "labels only");
            return DVZ_ERROR;
        }
        if (!(v3 || v4 || full) || policy->target_count < DVZ_AXES3D_TICK_TARGET_MIN ||
            policy->target_count > DVZ_AXES3D_MAX_TICKS || !isfinite(policy->min_pixel_spacing) ||
            !(policy->min_pixel_spacing > 0.0f))
        {
            log_error(
                "dvz_axes3d_set_tick_policy: invalid policy (target_count in [2, 64], positive "
                "min_pixel_spacing)");
            return DVZ_ERROR;
        }
        resolved.target_count = policy->target_count;
        resolved.min_pixel_spacing = policy->min_pixel_spacing;
    }
    axes->tick_policy[dim] = resolved;
    _axes3d_mark_dirty(axes);
    return DVZ_OK;
}



DvzResult dvz_axes3d_set_ticks(DvzAxes3D* axes, DvzDim dim, const DvzAxisTicks* ticks)
{
    if (!_axes3d_dim_valid(axes, dim, "dvz_axes3d_set_ticks"))
        return DVZ_ERROR;
    if (ticks == NULL)
    {
        axes->explicit_ticks[dim] = false;
        axes->explicit_labels[dim] = false;
        axes->explicit_count[dim] = 0;
        _axes3d_mark_dirty(axes);
        return DVZ_OK;
    }
    if (!DVZ_STRUCT_VALID(ticks, DvzAxisTicks, DVZ_AXIS_TICKS_3D_KNOWN_FLAGS) ||
        ticks->count > DVZ_AXES3D_MAX_TICKS || (ticks->count > 0 && ticks->values == NULL))
    {
        log_error("dvz_axes3d_set_ticks: invalid ticks (at most 64 values)");
        return DVZ_ERROR;
    }
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        if (!isfinite(ticks->values[i]))
        {
            log_error("dvz_axes3d_set_ticks: non-finite tick value");
            return DVZ_ERROR;
        }
    }
    axes->explicit_ticks[dim] = true;
    axes->explicit_labels[dim] = ticks->labels != NULL;
    axes->explicit_count[dim] = ticks->count;
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        axes->explicit_values[dim][i] = ticks->values[i];
        const char* label = ticks->labels != NULL ? ticks->labels[i] : NULL;
        // Preserve the plain tick API's bounded prefix without splitting a UTF-8 code point.
        const char* source = label != NULL ? label : "";
        size_t length = strlen(source);
        if (length >= DVZ_AXES3D_LABEL_SIZE)
        {
            length = DVZ_AXES3D_LABEL_SIZE - 1;
            while (length > 0 && ((uint8_t)source[length] & 0xc0) == 0x80)
                length--;
        }
        memcpy(axes->explicit_text[dim][i], source, length);
        axes->explicit_text[dim][i][length] = '\0';
    }
    _axes3d_mark_dirty(axes);
    return DVZ_OK;
}



static bool _axes3d_style_valid(const DvzAxes3DStyle* style)
{
    ANN(style);
    if (!DVZ_STRUCT_VALID(style, DvzAxes3DStyle, DVZ_AXES3D_STYLE_KNOWN_FLAGS))
        return false;
    const float lengths[] = {
        style->grid_width_px,      style->axis_width_px,      style->tick_length_px,
        style->tick_width_px,      style->tick_label_size_px, style->tick_label_gap_px,
        style->axis_label_size_px, style->axis_label_gap_px,
    };
    for (uint32_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++)
    {
        if (!isfinite(lengths[i]) || lengths[i] < 0.0f)
            return false;
    }
    if (!(style->tick_label_size_px > 0.0f) || !(style->axis_label_size_px > 0.0f))
        return false;
    if (style->grid_dash.count > DVZ_STROKE_DASH_MAX_ENTRIES)
        return false;
    return true;
}



DvzResult dvz_axes3d_set_style(DvzAxes3D* axes, const DvzAxes3DStyle* style)
{
    if (axes == NULL)
        return DVZ_ERROR;
    DvzAxes3DStyle resolved = style != NULL ? *style : dvz_axes3d_style();
    if (!_axes3d_style_valid(&resolved))
    {
        log_error("dvz_axes3d_set_style: invalid style");
        return DVZ_ERROR;
    }
    // Validate the dash on the grid visual first so a refused dash keeps the previous style.
    if (axes->grid != NULL && dvz_path_set_dash(axes->grid, &resolved.grid_dash) != DVZ_OK)
    {
        (void)dvz_path_set_dash(axes->grid, &axes->style.grid_dash);
        log_error("dvz_axes3d_set_style: invalid grid dash");
        return DVZ_ERROR;
    }
    axes->style = resolved;
    _axes3d_mark_dirty(axes);
    return DVZ_OK;
}



bool dvz_axes3d_selection(const DvzAxes3D* axes, DvzDim dim, DvzAxes3DSelection* out)
{
    if (axes == NULL || (uint32_t)dim > 2u || out == NULL ||
        !DVZ_STRUCT_VALID_SIZE(out, DvzAxes3DSelection) || !axes->has_selection)
        return false;
    *out = axes->selection[dim];
    return true;
}



/*************************************************************************************************/
/*  Frame preparation                                                                            */
/*************************************************************************************************/

/**
 * Build the camera-side rule input from the panel's draw matrices and plot viewport.
 *
 * DATA -> world is the box matrix, world -> eye the camera view (with the arcball), eye -> clip
 * the projection. The product is formed in float64 from the float32 draw matrices.
 */
static bool
_axes3d_rule_input(const DvzPanel* panel, DvzAxes3DRuleInput* out, float plot_offset[2])
{
    ANN(panel);
    ANN(out);
    memset(out, 0, sizeof(*out));
    const DvzPanelDataBox3D* box = &panel->data_box3d;
    for (uint32_t d = 0; d < 3; d++)
    {
        out->limits[d][0] = box->limits[d][0];
        out->limits[d][1] = box->limits[d][1];
    }

    float px = 0.0f, py = 0.0f, pw = 0.0f, ph = 0.0f;
    float qx = 0.0f, qy = 0.0f, qw = 0.0f, qh = 0.0f;
    _scene_panel_plot_pixel_rect(panel, &px, &py, &pw, &ph);
    _scene_panel_pixel_rect(panel, &qx, &qy, &qw, &qh);
    out->viewport_px[0] = (double)pw;
    out->viewport_px[1] = (double)ph;
    plot_offset[0] = px - qx;
    plot_offset[1] = py - qy;

    DvzMVP mvp = {0};
    _scene_panel_apply_mvp(panel, &mvp);
    double data[4][4] = {{0}};
    _scene_data_box3d_matrix(box, data);
    double model[4][4], view[4][4], proj[4][4];
    for (uint32_t c = 0; c < 4; c++)
    {
        for (uint32_t r = 0; r < 4; r++)
        {
            model[c][r] = (double)mvp.model[c][r];
            view[c][r] = (double)mvp.view[c][r];
            proj[c][r] = (double)mvp.proj[c][r];
        }
    }
    double tmp[4][4], eye_m[4][4];
    // Column-major products: (A B)[c][r] = sum_k A[k][r] B[c][k].
    for (uint32_t c = 0; c < 4; c++)
    {
        for (uint32_t r = 0; r < 4; r++)
        {
            double s = 0.0;
            for (uint32_t k = 0; k < 4; k++)
                s += model[k][r] * data[c][k];
            tmp[c][r] = s;
        }
    }
    for (uint32_t c = 0; c < 4; c++)
    {
        for (uint32_t r = 0; r < 4; r++)
        {
            double s = 0.0;
            for (uint32_t k = 0; k < 4; k++)
                s += view[k][r] * tmp[c][k];
            eye_m[c][r] = s;
        }
    }
    for (uint32_t c = 0; c < 4; c++)
    {
        for (uint32_t r = 0; r < 4; r++)
        {
            double s = 0.0;
            for (uint32_t k = 0; k < 4; k++)
                s += proj[k][r] * eye_m[c][k];
            out->data_to_clip[c][r] = s;
            out->data_to_eye[c][r] = eye_m[c][r];
        }
    }
    return pw > 0.0f && ph > 0.0f;
}



/** Pre-blend a pane color with the panel background (white without a solid background). */
static bool _axes3d_pane_color(const DvzAxes3D* axes, uint32_t dim, uint8_t out[4])
{
    ANN(axes);
    const uint8_t* c = axes->style.pane_color[dim];
    if (c[3] == 255)
    {
        memcpy(out, c, 4);
        return false;
    }
    float bg[3] = {1.0f, 1.0f, 1.0f};
    const DvzPanel* panel = axes->panel;
    if (panel->background_visual != NULL && panel->background.type == DVZ_PANEL_BACKGROUND_COLOR)
    {
        for (uint32_t k = 0; k < 3; k++)
            bg[k] = panel->background.color[k];
    }
    float a = (float)c[3] / 255.0f;
    for (uint32_t k = 0; k < 3; k++)
    {
        float v = a * (float)c[k] + (1.0f - a) * 255.0f * bg[k];
        out[k] = (uint8_t)fminf(255.0f, fmaxf(0.0f, roundf(v)));
    }
    out[3] = 255;
    return true;
}



/** Map one DATA point to box-world in float64, then store it as a float32 vertex. */
static void _axes3d_world_vertex(const DvzAxes3D* axes, const double p[3], vec3 out)
{
    double w[3] = {0};
    _scene_data_box3d_to_world(&axes->panel->data_box3d, p, w);
    for (uint32_t k = 0; k < 3; k++)
        out[k] = (float)w[k];
}



/**
 * Rebuild the panes and grids.
 *
 * Vertices are box-world positions computed in float64 from the DATA limits and tick values, so
 * an offset DATA range (for example 1e6 to 1e6 + 1) keeps its grid lines on their ticks. They are
 * attached in VIEW space (camera and arcball only, no DATA box matrix).
 *
 * @param axes the 3D axes
 * @param rule the selection
 * @param pane_rgba resolved (pre-blended) pane colors
 */
static void _axes3d_rebuild_geometry(
    DvzAxes3D* axes, const DvzAxes3DRuleAxis rule[3], const uint8_t pane_rgba[3][4])
{
    ANN(axes);
    double(*lim)[2] = axes->input.limits;

    // Panes: one quad on the far face of each axis.
    vec3 pane_pos[18];
    DvzColor pane_col[18];
    uint32_t pane_count = 0;
    for (uint32_t i = 0; i < 3; i++)
    {
        if ((axes->parts[i] & DVZ_AXES3D_PART_PANE) == 0)
            continue;
        uint32_t b = (i + 1) % 3 < (i + 2) % 3 ? (i + 1) % 3 : (i + 2) % 3;
        uint32_t c = 3 - i - b;
        const uint8_t* color = pane_rgba[i];
        const uint32_t sides[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const uint32_t order[6] = {0, 1, 2, 0, 2, 3};
        for (uint32_t v = 0; v < 6; v++)
        {
            double p[3];
            p[i] = lim[i][rule[i].far_side];
            p[b] = lim[b][sides[order[v]][0]];
            p[c] = lim[c][sides[order[v]][1]];
            _axes3d_world_vertex(axes, p, pane_pos[pane_count]);
            pane_col[pane_count] = (DvzColor){color[0], color[1], color[2], color[3]};
            pane_count++;
        }
    }
    if (pane_count > 0)
    {
        DvzVisualDataUpdate updates[] = {
            {.attr_name = "position", .data = pane_pos, .item_count = pane_count},
            {.attr_name = "color", .data = pane_col, .item_count = pane_count},
        };
        bool ok = dvz_visual_set_data_many(axes->pane, updates, 2) == 0;
        _axes3d_show(axes->pane, ok);
    }
    else
    {
        _axes3d_show(axes->pane, false);
    }

    // Grids: the lines of axis k at its tick values, on the far panes of the two other axes.
    vec3* pos = (vec3*)dvz_calloc(2 * DVZ_AXES3D_GRID_MAX, sizeof(vec3));
    DvzColor* col = (DvzColor*)dvz_calloc(2 * DVZ_AXES3D_GRID_MAX, sizeof(DvzColor));
    float* width = (float*)dvz_calloc(2 * DVZ_AXES3D_GRID_MAX, sizeof(float));
    uint32_t* lengths = (uint32_t*)dvz_calloc(DVZ_AXES3D_GRID_MAX, sizeof(uint32_t));
    uint32_t line_count = 0;
    if (pos != NULL && col != NULL && width != NULL && lengths != NULL)
    {
        const uint8_t* gc = axes->style.grid_color;
        for (uint32_t k = 0; k < 3; k++)
        {
            if ((axes->parts[k] & DVZ_AXES3D_PART_GRID) == 0)
                continue;
            for (uint32_t i = 0; i < 3; i++)
            {
                if (i == k)
                    continue;
                uint32_t other = 3 - i - k;
                for (uint32_t t = 0; t < axes->ticks[k].count; t++)
                {
                    if (line_count >= DVZ_AXES3D_GRID_MAX)
                        break;
                    double p0[3], p1[3];
                    p0[i] = p1[i] = lim[i][rule[i].far_side];
                    p0[k] = p1[k] = axes->ticks[k].values[t];
                    p0[other] = lim[other][0];
                    p1[other] = lim[other][1];
                    uint32_t n = 2 * line_count;
                    _axes3d_world_vertex(axes, p0, pos[n]);
                    _axes3d_world_vertex(axes, p1, pos[n + 1]);
                    col[n] = col[n + 1] = (DvzColor){gc[0], gc[1], gc[2], gc[3]};
                    // Line widths are screen-space attributes: the upload applies the device
                    // and user scales, so the style width is passed unscaled.
                    width[n] = width[n + 1] = axes->style.grid_width_px;
                    lengths[line_count++] = 2;
                }
            }
        }
    }
    bool grid_ok = false;
    if (line_count > 0 && axes->style.grid_width_px > 0.0f)
    {
        DvzVisualDataUpdate updates[] = {
            {.attr_name = "position", .data = pos, .item_count = 2 * line_count},
            {.attr_name = "color", .data = col, .item_count = 2 * line_count},
            {.attr_name = "line_width", .data = width, .item_count = 2 * line_count},
        };
        grid_ok = dvz_visual_set_data_many(axes->grid, updates, 3) == 0 &&
                  dvz_path_set_subpaths(axes->grid, line_count, lengths) == DVZ_OK;
    }
    _axes3d_show(axes->grid, grid_ok);
    dvz_free(pos);
    dvz_free(col);
    dvz_free(width);
    dvz_free(lengths);
    axes->geometry_rebuilds++;
}



/**
 * Measure one text item in panel pixels, or estimate it when the text cannot be measured.
 *
 * The text visual draws each item at `size * user_scale` panel pixels (the device scale only
 * selects the raster resolution), so the unscaled measured box is multiplied by the user scale
 * like every other overlay length.
 */
static void _axes3d_measure(
    const DvzAxes3D* axes, const char* text, uint8_t markup, float size, float spec_size, float* w,
    float* h)
{
    ANN(axes);
    const float us = axes->user_scale;
    if (!_text_visual_measure_markup(
            axes->panel->figure, axes->text, text, markup, size, spec_size, w, h) ||
        !(*w > 0.0f) || !(*h > 0.0f))
    {
        *w = DVZ_AXES3D_CHAR_WIDTH * size * (float)strlen(text);
        *h = size;
    }
    *w *= us;
    *h *= us;
}



typedef struct
{
    uint32_t count;
    uint8_t markup[DVZ_AXES3D_TEXT_MAX];
    bool has_markup;
    const char** strings;
    float (*positions)[3];
    float (*anchors)[2];
    float* sizes;
    DvzColor* colors;
    float* angles;
} DvzAxes3DTextItems;



static void _axes3d_text_push(
    DvzAxes3DTextItems* items, const char* text, const double pos[2], const float anchor[2],
    float size, const uint8_t color[4], float angle, uint8_t markup)
{
    if (items->count >= DVZ_AXES3D_TEXT_MAX)
        return;
    uint32_t i = items->count++;
    items->strings[i] = text;
    items->markup[i] = markup;
    items->has_markup |= markup != DVZ_TEXT_MARKUP_PLAIN;
    items->positions[i][0] = (float)pos[0];
    items->positions[i][1] = (float)pos[1];
    items->positions[i][2] = 0.0f;
    items->anchors[i][0] = anchor[0];
    items->anchors[i][1] = anchor[1];
    items->sizes[i] = size;
    items->colors[i] = (DvzColor){color[0], color[1], color[2], color[3]};
    items->angles[i] = angle;
}



static void _axes3d_bounds_add(DvzAxes3D* axes, float x0, float y0, float x1, float y1)
{
    ANN(axes);
    if (!axes->has_text_bounds)
    {
        axes->text_bounds[0] = x0;
        axes->text_bounds[1] = y0;
        axes->text_bounds[2] = x1;
        axes->text_bounds[3] = y1;
        axes->has_text_bounds = true;
        return;
    }
    axes->text_bounds[0] = fminf(axes->text_bounds[0], x0);
    axes->text_bounds[1] = fminf(axes->text_bounds[1], y0);
    axes->text_bounds[2] = fmaxf(axes->text_bounds[2], x1);
    axes->text_bounds[3] = fmaxf(axes->text_bounds[3], y1);
}



/**
 * Rebuild the axis lines, ticks and labels in panel pixels.
 *
 * @param axes the 3D axes
 * @param rule the selection
 */
static void _axes3d_rebuild_overlay(DvzAxes3D* axes, const DvzAxes3DRuleAxis rule[3])
{
    ANN(axes);
    const DvzAxes3DStyle* st = &axes->style;
    const float us = axes->user_scale;
    const double tick_len = (double)(st->tick_length_px * us);
    const double tick_gap = (double)(st->tick_label_gap_px * us);
    const double label_gap = (double)(st->axis_label_gap_px * us);
    const float spec_size = fmaxf(st->tick_label_size_px, st->axis_label_size_px);
    const double ox = axes->plot_offset_px[0];
    const double oy = axes->plot_offset_px[1];

    vec3* starts = (vec3*)dvz_calloc(DVZ_AXES3D_SEGMENT_MAX, sizeof(vec3));
    vec3* ends = (vec3*)dvz_calloc(DVZ_AXES3D_SEGMENT_MAX, sizeof(vec3));
    DvzColor* seg_col = (DvzColor*)dvz_calloc(DVZ_AXES3D_SEGMENT_MAX, sizeof(DvzColor));
    float* seg_w = (float*)dvz_calloc(DVZ_AXES3D_SEGMENT_MAX, sizeof(float));
    DvzAxes3DTextItems items = {0};
    // Each combined string can hold both full plain strings, one space and the terminator.
    char combined[3][2 * DVZ_AXES3D_LABEL_SIZE];
    items.strings = (const char**)dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(char*));
    items.positions = dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(*items.positions));
    items.anchors = dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(*items.anchors));
    items.sizes = (float*)dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(float));
    items.colors = (DvzColor*)dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(DvzColor));
    items.angles = (float*)dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(float));
    float(*boxes)[4] = dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(*boxes));
    bool* candidate = (bool*)dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(bool));
    bool* kept = (bool*)dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(bool));
    double(*tick_pos)[2] = dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(*tick_pos));
    uint32_t* tick_axis = (uint32_t*)dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(uint32_t));
    float(*tick_anchor)[2] = dvz_calloc(DVZ_AXES3D_TEXT_MAX, sizeof(*tick_anchor));
    if (starts == NULL || ends == NULL || seg_col == NULL || seg_w == NULL ||
        items.strings == NULL || items.positions == NULL || items.anchors == NULL ||
        items.sizes == NULL || items.colors == NULL || items.angles == NULL || boxes == NULL ||
        candidate == NULL || kept == NULL || tick_pos == NULL || tick_axis == NULL ||
        tick_anchor == NULL)
        goto cleanup;

    axes->has_text_bounds = false;
    const uint8_t* ac = st->axis_color;
    const DvzColor axis_color = {ac[0], ac[1], ac[2], ac[3]};
    uint32_t seg = 0;
    uint32_t tick_items = 0;
    uint32_t tick_index[DVZ_AXES3D_TEXT_MAX];

    // Pass 1: lines, ticks and tick-label candidates, in x, y, z order.
    for (uint32_t i = 0; i < 3; i++)
    {
        axes->selection[i].culled_labels = 0;
        if ((axes->parts[i] & DVZ_AXES3D_PART_AXIS) == 0)
            continue;
        const double* o = rule[i].outward_px;
        const double* e0 = rule[i].edge_px[0];
        const double* e1 = rule[i].edge_px[1];
        if (st->axis_width_px > 0.0f && seg < DVZ_AXES3D_SEGMENT_MAX)
        {
            starts[seg][0] = (float)(e0[0] + ox);
            starts[seg][1] = (float)(e0[1] + oy);
            ends[seg][0] = (float)(e1[0] + ox);
            ends[seg][1] = (float)(e1[1] + oy);
            seg_col[seg] = axis_color;
            seg_w[seg] = st->axis_width_px; // screen-space: scaled at upload
            seg++;
        }
        uint32_t b = (i + 1) % 3 < (i + 2) % 3 ? (i + 1) % 3 : (i + 2) % 3;
        uint32_t c = 3 - i - b;
        float anchor[2];
        _axes3d_tick_label_anchor(o, anchor);
        for (uint32_t t = 0; t < axes->ticks[i].count; t++)
        {
            double p[3], q[2];
            p[i] = axes->ticks[i].values[t];
            p[b] = axes->input.limits[b][rule[i].edge_side[0]];
            p[c] = axes->input.limits[c][rule[i].edge_side[1]];
            if (!_axes3d_project_px(&axes->input, p, q))
                continue;
            q[0] += ox;
            q[1] += oy;
            if (st->tick_width_px > 0.0f && tick_len > 0.0 && seg < DVZ_AXES3D_SEGMENT_MAX)
            {
                starts[seg][0] = (float)q[0];
                starts[seg][1] = (float)q[1];
                ends[seg][0] = (float)(q[0] + o[0] * tick_len);
                ends[seg][1] = (float)(q[1] + o[1] * tick_len);
                seg_col[seg] = axis_color;
                seg_w[seg] = st->tick_width_px;
                seg++;
            }
            const char* text = axes->ticks[i].labels[t];
            if (rule[i].labels_hidden || text[0] == '\0' || tick_items >= DVZ_AXES3D_TEXT_MAX)
                continue;
            double pos[2] = {
                q[0] + o[0] * (tick_len + tick_gap), q[1] + o[1] * (tick_len + tick_gap)};
            float w = 0.0f, h = 0.0f;
            _axes3d_measure(
                axes, text, DVZ_TEXT_MARKUP_PLAIN, st->tick_label_size_px, spec_size, &w, &h);
            float x0 = (float)pos[0] - anchor[0] * w;
            float y0 = (float)pos[1] - anchor[1] * h;
            // The cull margin is a fixed logical pad; the measured box carries the user scale.
            const float g = DVZ_AXES3D_LABEL_CULL_GROW_PX;
            boxes[tick_items][0] = x0 - g;
            boxes[tick_items][1] = y0 - g;
            boxes[tick_items][2] = x0 + w + g;
            boxes[tick_items][3] = y0 + h + g;
            candidate[tick_items] = true;
            tick_pos[tick_items][0] = pos[0];
            tick_pos[tick_items][1] = pos[1];
            tick_anchor[tick_items][0] = anchor[0];
            tick_anchor[tick_items][1] = anchor[1];
            tick_axis[tick_items] = i;
            tick_index[tick_items] = t;
            tick_items++;
        }
    }

    // Greedy collision culling across axes: the first placed label wins.
    (void)_axes3d_cull_boxes((const float(*)[4])boxes, candidate, tick_items, kept);
    float max_w[3] = {0};
    for (uint32_t k = 0; k < tick_items; k++)
    {
        uint32_t i = tick_axis[k];
        if (!kept[k])
        {
            axes->selection[i].culled_labels++;
            continue;
        }
        _axes3d_text_push(
            &items, axes->ticks[i].labels[tick_index[k]], tick_pos[k], tick_anchor[k],
            st->tick_label_size_px, ac, 0.0f, DVZ_TEXT_MARKUP_PLAIN);
        const float g = DVZ_AXES3D_LABEL_CULL_GROW_PX;
        _axes3d_bounds_add(
            axes, boxes[k][0] + g, boxes[k][1] + g, boxes[k][2] - g, boxes[k][3] - g);
        max_w[i] = fmaxf(max_w[i], boxes[k][2] - boxes[k][0] - 2.0f * g);
    }

    // Pass 2: axis labels, mid-edge, beyond the tick labels, along the projected edge.
    for (uint32_t i = 0; i < 3; i++)
    {
        if ((axes->parts[i] & DVZ_AXES3D_PART_AXIS) == 0)
            continue;
        const char* label = axes->labels[i];
        const char* offset = axes->ticks[i].offset_label;
        uint8_t markup = axes->label_markup[i];
        if (label[0] == '\0')
        {
            label = offset;
            markup = DVZ_TEXT_MARKUP_PLAIN;
        }
        else if (offset[0] != '\0' && markup == DVZ_TEXT_MARKUP_PLAIN)
        {
            dvz_snprintf(combined[i], sizeof(combined[i]), "%s %s", label, offset);
            label = combined[i];
        }
        if (label[0] == '\0')
            continue;
        uint32_t b = (i + 1) % 3 < (i + 2) % 3 ? (i + 1) % 3 : (i + 2) % 3;
        uint32_t c = 3 - i - b;
        double p[3], q[2];
        p[i] = 0.5 * (axes->input.limits[i][0] + axes->input.limits[i][1]);
        p[b] = axes->input.limits[b][rule[i].edge_side[0]];
        p[c] = axes->input.limits[c][rule[i].edge_side[1]];
        if (!_axes3d_project_px(&axes->input, p, q))
            continue;
        float lw = 0.0f, lh = 0.0f;
        const float size = st->axis_label_size_px;
        _axes3d_measure(axes, label, markup, size, spec_size, &lw, &lh);
        // Keep the numeric suffix out of the formula parser. Centre both items as one box.
        const bool split = markup != DVZ_TEXT_MARKUP_PLAIN && offset[0] != '\0';
        const float gap = 0.3f * size * us;
        const float label_w = lw;
        float offset_w = 0.0f, offset_h = 0.0f;
        if (split)
        {
            _axes3d_measure(
                axes, offset, DVZ_TEXT_MARKUP_PLAIN, size, spec_size, &offset_w, &offset_h);
            lw += gap + offset_w;
            lh = fmaxf(lh, offset_h);
        }
        double dist = _axes3d_axis_label_distance(
            rule[i].outward_px, rule[i].label_angle_deg, lw, lh, max_w[i],
            (double)(st->tick_label_size_px * us), tick_len, tick_gap, label_gap);
        double pos[2] = {
            q[0] + ox + rule[i].outward_px[0] * dist, q[1] + oy + rule[i].outward_px[1] * dist};
        const float center[2] = {0.5f, 0.5f};
        // Bounds of the rotated label box around its centre.
        double rad = rule[i].label_angle_deg * 3.14159265358979323846 / 180.0;
        float hx = 0.5f * (float)(fabs(cos(rad)) * lw + fabs(sin(rad)) * lh);
        float hy = 0.5f * (float)(fabs(sin(rad)) * lw + fabs(cos(rad)) * lh);
        _axes3d_bounds_add(
            axes, (float)pos[0] - hx, (float)pos[1] - hy, (float)pos[0] + hx, (float)pos[1] + hy);
        if (split)
        {
            // Positive rotation is counterclockwise in a panel with y down.
            double shift = 0.5 * (offset_w + gap);
            pos[0] -= shift * cos(rad);
            pos[1] += shift * sin(rad);
        }
        _axes3d_text_push(&items, label, pos, center, size, ac, (float)rad, markup);
        if (split)
        {
            double advance = 0.5 * (label_w + offset_w) + gap;
            pos[0] += advance * cos(rad);
            pos[1] -= advance * sin(rad);
            _axes3d_text_push(
                &items, offset, pos, center, size, ac, (float)rad, DVZ_TEXT_MARKUP_PLAIN);
        }
    }

    bool lines_ok = false;
    if (seg > 0)
    {
        DvzVisualDataUpdate updates[] = {
            {.attr_name = "position_start", .data = starts, .item_count = seg},
            {.attr_name = "position_end", .data = ends, .item_count = seg},
            {.attr_name = "color", .data = seg_col, .item_count = seg},
            {.attr_name = "line_width", .data = seg_w, .item_count = seg},
        };
        lines_ok = dvz_visual_set_data_many(axes->lines, updates, 4) == 0;
    }
    _axes3d_show(axes->lines, lines_ok);

    bool text_ok = false;
    if (items.count > 0)
    {
        DvzVisualDataUpdate updates[] = {
            {.attr_name = "position", .data = items.positions, .item_count = items.count},
            {.attr_name = "anchor", .data = items.anchors, .item_count = items.count},
            {.attr_name = "size", .data = items.sizes, .item_count = items.count},
            {.attr_name = "color", .data = items.colors, .item_count = items.count},
            {.attr_name = "angle", .data = items.angles, .item_count = items.count},
        };
        const uint8_t* markup = items.has_markup ? items.markup : NULL;
        text_ok = _scene_text_visual_set_markup(
                      axes->text, DVZ_TEXT_MARKUP_PLAIN, markup, items.count) == 0 &&
                  dvz_visual_set_strings(axes->text, "text", items.strings, items.count) == 0 &&
                  dvz_visual_set_data_many(axes->text, updates, 5) == 0;
    }
    _axes3d_show_text(axes, text_ok);
    axes->overlay_rebuilds++;

cleanup:
    dvz_free(starts);
    dvz_free(ends);
    dvz_free(seg_col);
    dvz_free(seg_w);
    dvz_free(items.strings);
    dvz_free(items.positions);
    dvz_free(items.anchors);
    dvz_free(items.sizes);
    dvz_free(items.colors);
    dvz_free(items.angles);
    dvz_free(boxes);
    dvz_free(candidate);
    dvz_free(kept);
    dvz_free(tick_pos);
    dvz_free(tick_axis);
    dvz_free(tick_anchor);
}



static void _axes3d_set_status(DvzAxes3D* axes, uint32_t status)
{
    ANN(axes);
    for (uint32_t i = 0; i < 3; i++)
    {
        DvzAxes3DSelection* s = &axes->selection[i];
        *s = (DvzAxes3DSelection){
            DVZ_STRUCT_INIT_FIELDS(DvzAxes3DSelection),
            .camera_revision = axes->camera_revision,
            .status = status,
        };
    }
    axes->has_selection = true;
}



/**
 * Prepare the 3D axes of one panel for the next frame.
 *
 * @param axes the 3D axes
 */
static void _axes3d_prepare(DvzAxes3D* axes)
{
    ANN(axes);
    DvzPanel* panel = axes->panel;
    if (!axes->visible)
    {
        _axes3d_hide_all(axes);
        axes->input_valid = false;
        axes->dirty = false;
        return;
    }

    DvzAxes3DRuleInput input = {0};
    float offset[2] = {0};
    bool has_box = panel->has_data_box3d && panel->camera != NULL;
    bool viewport_ok = has_box && _axes3d_rule_input(panel, &input, offset);
    float us = _scene_scale_or_one(panel->figure->user_scale);
    float screen = _scene_screen_scale(panel->figure);

    // Resolved pane colors: pre-blending reads the panel background, which has no dirty hook.
    uint8_t pane_rgba[3][4] = {{0}};
    bool preblended = false;
    for (uint32_t i = 0; i < 3; i++)
    {
        if ((axes->parts[i] & DVZ_AXES3D_PART_PANE) != 0)
            preblended = _axes3d_pane_color(axes, i, pane_rgba[i]) || preblended;
    }
    const bool panes_same =
        !axes->key_valid || memcmp(axes->key_pane, pane_rgba, sizeof(pane_rgba)) == 0;

    if (!axes->dirty && axes->input_valid && memcmp(&input, &axes->input, sizeof(input)) == 0 &&
        offset[0] == axes->plot_offset_px[0] && offset[1] == axes->plot_offset_px[1] &&
        us == axes->user_scale && screen == axes->screen_scale && panes_same)
        return; // nothing changed since the last prepared frame
    axes->screen_scale = screen;

    axes->input = input;
    axes->input_valid = true;
    axes->plot_offset_px[0] = offset[0];
    axes->plot_offset_px[1] = offset[1];
    axes->user_scale = us;
    axes->camera_revision++;

    if (!has_box || !viewport_ok)
    {
        _axes3d_set_status(
            axes,
            !panel->has_data_box3d ? DVZ_AXES3D_STATUS_NO_DATA_BOX : DVZ_AXES3D_STATUS_DEGENERATE);
        _axes3d_hide_all(axes);
        axes->dirty = false;
        return;
    }

    DvzAxes3DRuleAxis rule[3] = {0};
    uint32_t status = _axes3d_rule_select(&axes->input, rule);
    _axes3d_set_status(axes, status);
    if (status != DVZ_AXES3D_STATUS_OK)
    {
        _axes3d_hide_all(axes);
        axes->dirty = false;
        return;
    }

    for (uint32_t i = 0; i < 3; i++)
    {
        uint32_t target = _axes3d_tick_target(&axes->tick_policy[i], rule[i].edge_length_px);
        _axes3d_resolve_ticks(axes, i, target);
        DvzAxes3DSelection* s = &axes->selection[i];
        s->far_side = rule[i].far_side;
        s->tick_edge = rule[i].tick_edge;
        s->outward_px[0] = (float)rule[i].outward_px[0];
        s->outward_px[1] = (float)rule[i].outward_px[1];
        s->edge_length_px = (float)rule[i].edge_length_px;
        s->label_angle_deg = (float)rule[i].label_angle_deg;
        s->tick_target = target;
        s->labels_hidden = rule[i].labels_hidden;
    }

    for (uint32_t i = 0; i < 3 && preblended; i++)
        axes->selection[i].flags |= DVZ_AXES3D_SELECTION_PANE_PREBLENDED;

    // Geometry key: far sides, the DATA box (limits and world aspect), tick values and resolved
    // pane colors (the style and parts go through dirty; widths are scaled at upload).
    const double* aspect = panel->data_box3d.box_aspect;
    bool key_same = axes->key_valid && !axes->dirty && panes_same;
    for (uint32_t i = 0; i < 3 && key_same; i++)
    {
        key_same =
            axes->key_far[i] == rule[i].far_side && axes->key_limits[i][0] == input.limits[i][0] &&
            axes->key_limits[i][1] == input.limits[i][1] && axes->key_aspect[i] == aspect[i] &&
            axes->key_tick_count[i] == axes->ticks[i].count &&
            memcmp(
                axes->key_ticks[i], axes->ticks[i].values,
                axes->ticks[i].count * sizeof(double)) == 0;
    }
    if (!key_same)
    {
        _axes3d_rebuild_geometry(axes, rule, (const uint8_t(*)[4])pane_rgba);
        memcpy(axes->key_pane, pane_rgba, sizeof(pane_rgba));
        for (uint32_t i = 0; i < 3; i++)
        {
            axes->key_far[i] = rule[i].far_side;
            axes->key_limits[i][0] = input.limits[i][0];
            axes->key_limits[i][1] = input.limits[i][1];
            axes->key_aspect[i] = aspect[i];
            axes->key_tick_count[i] = axes->ticks[i].count;
            memcpy(
                axes->key_ticks[i], axes->ticks[i].values, axes->ticks[i].count * sizeof(double));
        }
        axes->key_valid = true;
    }
    _axes3d_rebuild_overlay(axes, rule);
    axes->dirty = false;
}



/**
 * Prepare the 3D axes of every panel of a figure from the live camera.
 *
 * @param figure the figure
 */
void _scene_prepare_axes3d_visuals(DvzFigure* figure)
{
    if (figure == NULL)
        return;
    for (uint32_t pi = 0; pi < figure->panel_count; pi++)
    {
        DvzPanel* panel = &figure->panels[pi];
        if (panel->axes3d != NULL && panel->figure == figure)
            _axes3d_prepare(panel->axes3d);
    }
}
