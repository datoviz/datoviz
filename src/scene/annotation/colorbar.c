/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene colorbar annotations                                                                   */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "annotation/axis_internal.h"
#include "annotation/text_internal.h"
#include "annotation/text_visual_bridge.h"
#include "colormap_internal.h"
#include "core/format_state_internal.h"
#include "core/generated_visual_policy.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "prepare_internal.h"
#include "scale_internal.h"
#include "visuals/_visual_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define COLORBAR_RAMP_SEGMENTS 64u
#define COLORBAR_VERTICAL_RESERVE_PX 140.0f
#define COLORBAR_HORIZONTAL_RESERVE_PX 96.0f
#define COLORBAR_RAMP_THICKNESS_PX 36.0f
#define COLORBAR_EDGE_OFFSET_PX 0.0f
#define COLORBAR_PLOT_GAP_PX   12.0f
#define COLORBAR_TICK_LENGTH_PX 6.0f
#define COLORBAR_LABEL_GAP_PX 6.0f
#define COLORBAR_TITLE_GAP_PX 8.0f
#define COLORBAR_OUTER_MARGIN_PX 32.0f
#define COLORBAR_TICK_WIDTH_PX 1.0f
#define COLORBAR_TICK_TEXT_SIZE_PX 12.0f
#define COLORBAR_TITLE_TEXT_SIZE_PX 16.0f
#define COLORBAR_TITLE_VERTICAL_ANGLE 1.57079632679f
#define COLORBAR_EPS 1e-12
#define COLORBAR_LAYOUT_EPS 1e-3f
#define DVZ_COLORBAR_DESC_KNOWN_FLAGS 0u
#define DVZ_COLORBAR_TICKS_KNOWN_FLAGS 0u



/*************************************************************************************************/
/*  Function prototypes                                                                          */
/*************************************************************************************************/

static void _colorbar_hide(DvzColorbar* colorbar);
static void _colorbar_apply_auto_reserve(DvzColorbar* colorbar);
static float _colorbar_effective_reserve_px(DvzColorbar* colorbar);
static bool _colorbar_ensure_visuals(DvzColorbar* colorbar);



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Mark one retained colorbar layout as dirty.
 *
 * @param colorbar the colorbar
 */
void _scene_mark_colorbar_dirty(DvzColorbar* colorbar)
{
    if (colorbar == NULL)
        return;
    colorbar->dirty = true;
    colorbar->version = colorbar->version == UINT64_MAX ? 1 : colorbar->version + 1;
    _colorbar_apply_auto_reserve(colorbar);
    _scene_notify_request_frame(colorbar->panel != NULL ? colorbar->panel->figure : NULL);
}


/**
 * Validate public colorbar descriptor ABI fields.
 *
 * @param desc the colorbar descriptor
 * @return whether the descriptor is accepted
 */
static bool _colorbar_desc_validate(const DvzColorbarDesc* desc)
{
    if (desc == NULL)
        return true;
    if (!DVZ_STRUCT_VALID(desc, DvzColorbarDesc, DVZ_COLORBAR_DESC_KNOWN_FLAGS))
    {
        log_error("invalid colorbar descriptor ABI");
        return false;
    }
    return true;
}


/**
 * Validate public colorbar explicit tick descriptor ABI and payload fields.
 *
 * @param ticks the colorbar tick descriptor
 * @return whether the descriptor is accepted
 */
static bool _colorbar_ticks_validate(const DvzColorbarTicks* ticks)
{
    if (ticks == NULL)
        return false;
    if (!DVZ_STRUCT_VALID(ticks, DvzColorbarTicks, DVZ_COLORBAR_TICKS_KNOWN_FLAGS))
    {
        log_error("invalid DvzColorbarTicks ABI prologue");
        return false;
    }
    if (ticks->count > DVZ_SCENE_MAX_COLORBAR_TICKS)
        return false;
    if (ticks->count > 0 && ticks->values == NULL)
        return false;
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        if (!isfinite(ticks->values[i]))
            return false;
        if (ticks->labels != NULL)
        {
            if (ticks->labels[i] == NULL)
                return false;
            if (strlen(ticks->labels[i]) >= DVZ_SCENE_LABEL_SIZE)
                return false;
        }
    }
    return true;
}


/**
 * Return whether a colorbar anchor is supported by the first rendered slice.
 *
 * @param anchor the anchor
 * @return whether the anchor is a panel edge
 */
static bool _colorbar_anchor_supported(DvzSceneAnchor anchor)
{
    return anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT || anchor == DVZ_SCENE_ANCHOR_PANEL_RIGHT ||
           anchor == DVZ_SCENE_ANCHOR_PANEL_TOP || anchor == DVZ_SCENE_ANCHOR_PANEL_BOTTOM;
}


/**
 * Return the default attached reserve for a colorbar orientation.
 *
 * @param orientation the colorbar orientation
 * @return default reserve in logical pixels
 */
static float _colorbar_default_reserve_px(DvzColorbarOrientation orientation)
{
    return orientation == DVZ_COLORBAR_ORIENTATION_HORIZONTAL ? COLORBAR_HORIZONTAL_RESERVE_PX :
                                                               COLORBAR_VERTICAL_RESERVE_PX;
}



/**
 * Return the default attached edge for a colorbar orientation.
 *
 * @param orientation the colorbar orientation
 * @return the default panel-edge anchor
 */
static DvzSceneAnchor _colorbar_default_anchor(DvzColorbarOrientation orientation)
{
    return orientation == DVZ_COLORBAR_ORIENTATION_HORIZONTAL ? DVZ_SCENE_ANCHOR_PANEL_BOTTOM :
                                                               DVZ_SCENE_ANCHOR_PANEL_RIGHT;
}



/**
 * Return whether an edge anchor matches a colorbar orientation.
 *
 * @param orientation the colorbar orientation
 * @param anchor the panel-edge anchor
 * @return whether the anchor can host the oriented colorbar
 */
static bool _colorbar_anchor_matches_orientation(
    DvzColorbarOrientation orientation, DvzSceneAnchor anchor)
{
    if (orientation == DVZ_COLORBAR_ORIENTATION_HORIZONTAL)
    {
        return anchor == DVZ_SCENE_ANCHOR_PANEL_TOP || anchor == DVZ_SCENE_ANCHOR_PANEL_BOTTOM;
    }
    return anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT || anchor == DVZ_SCENE_ANCHOR_PANEL_RIGHT;
}




/**
 * Return a positive descriptor value or its fallback.
 *
 * @param value descriptor value
 * @param fallback default value
 * @return value when positive, otherwise fallback
 */
static float _colorbar_positive_or_default(float value, float fallback)
{
    return value > 0.0f && isfinite(value) ? value : fallback;
}



/**
 * Report a colorbar realization error through logs and optional diagnostics.
 *
 * @param report optional diagnostic report
 * @param message the diagnostic message
 */
static void _colorbar_report(DvzDiagnosticReport* report, const char* message)
{
    ANN(message);
    log_error("%s", message);
    if (report != NULL)
        (void)dvz_diagnostic_report_add(report, message);
}



/**
 * Hide one invalid colorbar and report the validation failure once per dirty cycle.
 *
 * @param colorbar the colorbar
 * @param report optional diagnostic report
 * @param message the diagnostic message
 */
static void _colorbar_fail(DvzColorbar* colorbar, DvzDiagnosticReport* report, const char* message)
{
    ANN(colorbar);
    ANN(message);
    if (colorbar->dirty || report != NULL)
        _colorbar_report(report, message);
    colorbar->dirty = false;
    _colorbar_hide(colorbar);
}



/**
 * Return whether a colorbar is laid out vertically.
 *
 * @param colorbar the colorbar
 * @return whether the orientation is vertical
 */
static bool _colorbar_vertical(const DvzColorbar* colorbar)
{
    ANN(colorbar);
    return colorbar->orientation == DVZ_COLORBAR_ORIENTATION_VERTICAL;
}



/**
 * Resolve a readable colorbar foreground color from the panel background.
 *
 * @param colorbar the colorbar
 * @return black or white foreground color
 */
static DvzColor _colorbar_foreground_color(const DvzColorbar* colorbar)
{
    ANN(colorbar);
    const DvzPanel* panel = colorbar->panel;
    if (
        panel == NULL || panel->background_visual == NULL ||
        (panel->background_type != DVZ_PANEL_BACKGROUND_COLOR &&
         panel->background_type != DVZ_PANEL_BACKGROUND_LINEAR_GRADIENT))
    {
        return dvz_color_rgb(0, 0, 0);
    }

    const int color_idx = _attr_index(panel->background_visual, "color");
    if (color_idx < 0)
        return dvz_color_rgb(0, 0, 0);
    const DvzVisualAttr* attr = &panel->background_visual->attrs[color_idx];
    if (attr->data == NULL || attr->item_count == 0)
        return dvz_color_rgb(0, 0, 0);

    const DvzColor* colors = (const DvzColor*)attr->data;
    double luminance = 0.0;
    for (uint64_t i = 0; i < attr->item_count; i++)
    {
        const double alpha = (double)colors[i].a / 255.0;
        const double r = alpha * (double)colors[i].r + (1.0 - alpha) * 255.0;
        const double g = alpha * (double)colors[i].g + (1.0 - alpha) * 255.0;
        const double b = alpha * (double)colors[i].b + (1.0 - alpha) * 255.0;
        luminance += 0.2126 * r + 0.7152 * g + 0.0722 * b;
    }
    luminance /= (double)attr->item_count;
    return luminance < 128.0 ? dvz_color_rgb(255, 255, 255) : dvz_color_rgb(0, 0, 0);
}



/**
 * Add one reserve contribution in place.
 *
 * @param reserve reserve accumulator
 * @param contribution reserve contribution
 */
static void _colorbar_reserve_add(
    DvzPanelReserve* reserve, const DvzPanelReserve* contribution)
{
    ANN(reserve);
    ANN(contribution);
    reserve->left_px += contribution->left_px;
    reserve->right_px += contribution->right_px;
    reserve->top_px += contribution->top_px;
    reserve->bottom_px += contribution->bottom_px;
}



/**
 * Return non-colorbar reserve contributions already present on one panel.
 *
 * @param panel panel
 * @return existing base, axis, legend, and title reserves
 */
static DvzPanelReserve _colorbar_existing_outer_reserve(const DvzPanel* panel)
{
    ANN(panel);
    DvzPanelReserve reserve = panel->base_reserve;
    _colorbar_reserve_add(&reserve, &panel->axis_reserve);
    _colorbar_reserve_add(&reserve, &panel->legend_reserve);
    _colorbar_reserve_add(&reserve, &panel->title_reserve);
    return reserve;
}



/**
 * Return the default colorbar outer margin only for sides without an existing reserve.
 *
 * @param existing existing non-colorbar reserve on one side
 * @return default outer margin contribution
 */
static float _colorbar_default_outer_margin(float existing)
{
    return existing > COLORBAR_LAYOUT_EPS ? 0.0f : COLORBAR_OUTER_MARGIN_PX;
}



/**
 * Refresh aggregate attached colorbar reserve for one panel.
 *
 * @param panel the panel
 */
void _scene_panel_refresh_colorbar_reserve(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    DvzPanelReserve reserve = {0};
    DvzPanelReserve outer_margin = {0};
    DvzPanelReserve existing = _colorbar_existing_outer_reserve(panel);
    for (uint32_t i = 0; i < panel->colorbar_count; i++)
    {
        DvzColorbar* colorbar = panel->colorbars[i];
        if (colorbar == NULL || colorbar->panel != panel)
            continue;
        DvzPanelReserve applied = {0};
        if (colorbar->placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED &&
            _colorbar_anchor_supported(colorbar->anchor))
        {
            float reserve_px = _colorbar_effective_reserve_px(colorbar);
            applied.left_px = _colorbar_default_outer_margin(existing.left_px);
            applied.right_px = _colorbar_default_outer_margin(existing.right_px);
            applied.top_px = _colorbar_default_outer_margin(existing.top_px);
            applied.bottom_px = _colorbar_default_outer_margin(existing.bottom_px);
            outer_margin.left_px = fmaxf(outer_margin.left_px, applied.left_px);
            outer_margin.right_px = fmaxf(outer_margin.right_px, applied.right_px);
            outer_margin.top_px = fmaxf(outer_margin.top_px, applied.top_px);
            outer_margin.bottom_px = fmaxf(outer_margin.bottom_px, applied.bottom_px);
            switch (colorbar->anchor)
            {
            case DVZ_SCENE_ANCHOR_PANEL_LEFT:
                applied.left_px += reserve_px;
                reserve.left_px += reserve_px;
                break;
            case DVZ_SCENE_ANCHOR_PANEL_RIGHT:
                applied.right_px += reserve_px;
                reserve.right_px += reserve_px;
                break;
            case DVZ_SCENE_ANCHOR_PANEL_TOP:
                applied.top_px += reserve_px;
                reserve.top_px += reserve_px;
                break;
            case DVZ_SCENE_ANCHOR_PANEL_BOTTOM:
                applied.bottom_px += reserve_px;
                reserve.bottom_px += reserve_px;
                break;
            default:
                break;
            }
        }
        colorbar->auto_reserve = applied;
    }
    reserve.left_px += outer_margin.left_px;
    reserve.right_px += outer_margin.right_px;
    reserve.top_px += outer_margin.top_px;
    reserve.bottom_px += outer_margin.bottom_px;
    // End tick labels need the room the other reserves leave above and below the plot. Aligned
    // grids reserve them through the natural overhang instead (_scene_panel_measure_natural()).
    if (!_scene_panel_is_aligned(panel))
    {
        DvzPanelReserve overhang = {0};
        _scene_panel_colorbar_overhang(panel, &overhang);
        reserve.left_px += fmaxf(0.0f, overhang.left_px - existing.left_px - reserve.left_px);
        reserve.right_px += fmaxf(0.0f, overhang.right_px - existing.right_px - reserve.right_px);
        reserve.top_px += fmaxf(0.0f, overhang.top_px - existing.top_px - reserve.top_px);
        reserve.bottom_px +=
            fmaxf(0.0f, overhang.bottom_px - existing.bottom_px - reserve.bottom_px);
    }
    _scene_panel_set_colorbar_reserve(panel, &reserve);
}



/**
 * Apply the deterministic first-slice panel reserve for a colorbar edge.
 *
 * @param colorbar the colorbar
 */
static void _colorbar_apply_auto_reserve(DvzColorbar* colorbar)
{
    ANN(colorbar);
    if (colorbar->panel == NULL)
        return;
    _scene_panel_refresh_colorbar_reserve(colorbar->panel);
}


/**
 * Convert panel-local pixels to fixed panel visual coordinates.
 *
 * @param width panel width in pixels
 * @param height panel height in pixels
 * @param x x coordinate in pixels from the panel left
 * @param y y coordinate in pixels from the panel top
 * @param z z coordinate
 * @param out output visual position
 */
static void _colorbar_pixel_to_visual(
    float width, float height, float x, float y, float z, float out[3])
{
    ANN(out);
    out[0] = width > 0.0f ? 2.0f * x / width - 1.0f : -1.0f;
    out[1] = height > 0.0f ? 1.0f - 2.0f * y / height : 1.0f;
    out[2] = z;
}



/**
 * Return a nice step size with the standard 1/2/5 ladder.
 *
 * @param range raw step size
 * @param round_to_nearest whether to round to the nearest nice value
 * @return nice step size
 */
static double _colorbar_nice_number(double range, bool round_to_nearest)
{
    if (!(range > 0.0) || !isfinite(range))
        return 1.0;
    double exponent = floor(log10(range));
    double fraction = range / pow(10.0, exponent);
    double nice_fraction = 10.0;
    if (round_to_nearest)
    {
        if (fraction < 1.5)
            nice_fraction = 1.0;
        else if (fraction < 3.0)
            nice_fraction = 2.0;
        else if (fraction < 7.0)
            nice_fraction = 5.0;
    }
    else
    {
        if (fraction <= 1.0)
            nice_fraction = 1.0;
        else if (fraction <= 2.0)
            nice_fraction = 2.0;
        else if (fraction <= 5.0)
            nice_fraction = 5.0;
    }
    return nice_fraction * pow(10.0, exponent);
}



/**
 * Fill deterministic colorbar ticks for a domain.
 *
 * @param colorbar the colorbar
 * @param min domain minimum
 * @param max domain maximum
 */
static void _colorbar_compute_ticks(DvzColorbar* colorbar, double min, double max)
{
    ANN(colorbar);
    colorbar->tick_count = 0;
    if (!isfinite(min) || !isfinite(max) || !(max > min))
        return;
    double step = _colorbar_nice_number((max - min) / 4.0, true);
    if (!(step > 0.0) || !isfinite(step))
        return;
    colorbar->ticks[colorbar->tick_count++] = min;
    double first = ceil(min / step) * step;
    for (double value = first; value < max - 0.5 * COLORBAR_EPS; value += step)
    {
        if (value <= min + 0.5 * COLORBAR_EPS)
            continue;
        if (colorbar->tick_count + 1 >= DVZ_SCENE_MAX_COLORBAR_TICKS)
            break;
        colorbar->ticks[colorbar->tick_count++] = value;
    }
    if (colorbar->tick_count < DVZ_SCENE_MAX_COLORBAR_TICKS)
        colorbar->ticks[colorbar->tick_count++] = max;
}


/**
 * Resolve active tick values from explicit colorbar ticks or the automatic tick ladder.
 *
 * @param colorbar the colorbar
 * @param min domain minimum
 * @param max domain maximum
 */
static void _colorbar_resolve_ticks(DvzColorbar* colorbar, double min, double max)
{
    ANN(colorbar);
    colorbar->tick_count = 0;
    if (colorbar->explicit_ticks_enabled)
    {
        colorbar->tick_count = colorbar->explicit_tick_count;
        for (uint32_t i = 0; i < colorbar->explicit_tick_count; i++)
            colorbar->ticks[i] = colorbar->explicit_ticks[i];
        return;
    }
    _colorbar_compute_ticks(colorbar, min, max);
}



/**
 * Format one colorbar tick label.
 *
 * @param colorbar the colorbar
 * @param value tick value
 * @param out output label buffer
 * @param out_size output label buffer size
 */
static void _colorbar_format_tick(
    const DvzColorbar* colorbar, double value, char* out, uint32_t out_size)
{
    ANN(colorbar);
    ANN(colorbar->scale);
    ANN(out);
    if (out_size == 0)
        return;
    const DvzSceneFormatState* format =
        colorbar->has_format ? &colorbar->format : &colorbar->scale->format;
    int32_t precision = format->precision;
    if (precision < 0)
        precision = 0;
    if (precision > 12)
        precision = 12;

    char value_str[64] = {0};
    if (format->scientific)
        dvz_snprintf(value_str, sizeof(value_str), "%.*e", precision, value);
    else
        dvz_snprintf(value_str, sizeof(value_str), "%.*f", precision, value);
    if (format->trim_trailing_zeros && !format->scientific)
    {
        char* dot = strchr(value_str, '.');
        if (dot != NULL)
        {
            char* end = value_str + strlen(value_str);
            while (end > dot + 1 && end[-1] == '0')
                *(--end) = '\0';
            if (end > dot && end[-1] == '.')
                *(--end) = '\0';
        }
    }

    char unit[32] = {0};
    if (format->unit[0] != '\0')
        dvz_strlcpy(unit, format->unit, sizeof(unit));
    else if (colorbar->scale->unit[0] != '\0')
        dvz_strlcpy(unit, colorbar->scale->unit, sizeof(unit));
    if (format->show_unit && unit[0] != '\0')
        dvz_snprintf(
            out, out_size, "%s%s %s%s", format->prefix, value_str, unit, format->suffix);
    else
        dvz_snprintf(out, out_size, "%s%s%s", format->prefix, value_str, format->suffix);
}


/**
 * Resolve one colorbar tick label from explicit labels or the formatter.
 *
 * @param colorbar the colorbar
 * @param index tick index
 * @param value tick value
 * @param out output label buffer
 * @param out_size output label buffer size
 */
static void _colorbar_tick_label(
    const DvzColorbar* colorbar, uint32_t index, double value, char* out, uint32_t out_size)
{
    ANN(colorbar);
    ANN(out);
    if (out_size == 0)
        return;
    out[0] = '\0';
    if (colorbar->explicit_ticks_enabled && colorbar->explicit_tick_labels_set &&
        index < colorbar->explicit_tick_count)
    {
        dvz_strlcpy(out, colorbar->explicit_tick_labels[index], out_size);
        return;
    }
    _colorbar_format_tick(colorbar, value, out, out_size);
}



/**
 * Estimate one adornment text run width in pixels.
 *
 * @param text text string
 * @param size text size in pixels
 * @return conservative width estimate in pixels
 */
static float _colorbar_text_width_px(const char* text, float size)
{
    if (text == NULL || text[0] == '\0')
        return 0.0f;
    return 0.60f * size * (float)strlen(text);
}



/**
 * Return one tick-label box in pixels.
 *
 * Colour bars in aligned grids measure the label with their own text visual and font, so the
 * shared band matches the drawn text; other colour bars keep the character-count width and the
 * text size as height.
 *
 * @param colorbar colorbar
 * @param label tick label
 * @param out_w output label width in pixels
 * @param out_h output label height in pixels
 */
static void
_colorbar_label_box_px(DvzColorbar* colorbar, const char* label, uint32_t index, float* out_w, float* out_h)
{
    ANN(colorbar);
    ANN(out_w);
    ANN(out_h);
    *out_w = 0.0f;
    *out_h = 0.0f;
    if (label == NULL || label[0] == '\0')
        return;
    DvzPanel* panel = colorbar->panel;
    const float size = colorbar->rows != NULL && colorbar->tick_is_minor[index] ?
                           colorbar->minor_tick_label_size_px : COLORBAR_TICK_TEXT_SIZE_PX;
    if (panel != NULL && (_scene_panel_is_aligned(panel) || colorbar->rows != NULL) &&
        (colorbar->text_visual != NULL || _colorbar_ensure_visuals(colorbar)))
    {
        float spec_size =
            colorbar->title[0] != '\0' ? COLORBAR_TITLE_TEXT_SIZE_PX : size;
        float width = 0.0f;
        float height = 0.0f;
        const uint32_t markup = colorbar->rows == NULL ? DVZ_TEXT_MARKUP_PLAIN :
                                                        colorbar->tick_markup[index];
        if (_text_visual_measure_markup(
                panel->figure, colorbar->text_visual, label, markup, size, spec_size,
                &width, &height) &&
            isfinite(width) && width >= 0.0f && isfinite(height) && height >= 0.0f)
        {
            *out_w = width;
            *out_h = height;
            return;
        }
    }
    *out_w = _colorbar_text_width_px(label, size);
    *out_h = size;
}



/**
 * Return one tick-label width in pixels.
 *
 * @param colorbar colorbar
 * @param label tick label
 * @return label width in pixels (_colorbar_label_box_px())
 */
static float _colorbar_label_width_px(DvzColorbar* colorbar, const char* label, uint32_t index)
{
    float width = 0.0f;
    float height = 0.0f;
    _colorbar_label_box_px(colorbar, label, index, &width, &height);
    return width;
}



/**
 * Return the maximum formatted tick-label width in pixels.
 *
 * @param colorbar colorbar
 * @param min scale minimum
 * @param max scale maximum
 * @return maximum label width
 */
static float _colorbar_tick_label_width_px(DvzColorbar* colorbar, double min, double max)
{
    ANN(colorbar);
    if (!isfinite(min) || !isfinite(max) || !(max > min))
        return 0.0f;
    _colorbar_resolve_ticks(colorbar, min, max);
    float width = 0.0f;
    for (uint32_t i = 0; i < colorbar->tick_count && i < DVZ_SCENE_MAX_COLORBAR_TICKS; i++)
    {
        char label[DVZ_SCENE_LABEL_SIZE] = {0};
        _colorbar_tick_label(colorbar, i, colorbar->ticks[i], label, sizeof(label));
        width = fmaxf(width, _colorbar_label_width_px(colorbar, label, i));
    }
    return width;
}



/**
 * Measure the title lane once per layout or placement pass with the same font metrics.
 *
 * @param colorbar colorbar
 * @return title lane in logical pixels
 */
static float _colorbar_title_lane(DvzColorbar* colorbar)
{
    float title_lane = colorbar->title[0] != '\0' ? COLORBAR_TITLE_TEXT_SIZE_PX : 0.0f;
    // A rotated multiline title consumes the full block height across its lane.
    if (colorbar->title[0] != '\0' &&
        (colorbar->title_markup == DVZ_TEXT_MARKUP_MATHTEXT ||
         strchr(colorbar->title, '\n') != NULL) &&
        colorbar->panel != NULL &&
        (colorbar->text_visual != NULL || _colorbar_ensure_visuals(colorbar)))
    {
        float width = 0.0f;
        float height = 0.0f;
        if (_text_visual_measure_markup(
                colorbar->panel->figure, colorbar->text_visual, colorbar->title,
                colorbar->title_markup, COLORBAR_TITLE_TEXT_SIZE_PX, COLORBAR_TITLE_TEXT_SIZE_PX,
                &width, &height) &&
            isfinite(height) && height > title_lane)
            title_lane = height;
    }
    return title_lane;
}



/**
 * Return the content-aware attached reserve for one colorbar.
 *
 * @param colorbar colorbar
 * @return effective reserve in pixels
 */
static float _colorbar_effective_reserve_px(DvzColorbar* colorbar)
{
    ANN(colorbar);
    float reserve_px = _colorbar_positive_or_default(
        colorbar->reserve_px, _colorbar_default_reserve_px(colorbar->orientation));
    if (colorbar->placement_mode != DVZ_COLORBAR_PLACEMENT_ATTACHED || colorbar->scale == NULL)
        return reserve_px;

    double min = colorbar->scale->has_view_range ? colorbar->scale->view_min :
                                                    colorbar->scale->domain_min;
    double max = colorbar->scale->has_view_range ? colorbar->scale->view_max :
                                                    colorbar->scale->domain_max;
    float label_lane = colorbar->scale->has_domain ?
                           _colorbar_tick_label_width_px(colorbar, min, max) :
                           0.0f;
    float title_lane = _colorbar_title_lane(colorbar);
    float title_gap = colorbar->title[0] != '\0' ? COLORBAR_TITLE_GAP_PX : 0.0f;
    float required = colorbar->edge_offset_px + colorbar->plot_gap_px + colorbar->ramp_width_px +
                     colorbar->tick_length_px + colorbar->label_gap_px + label_lane + title_gap +
                     title_lane;
    if (!_colorbar_vertical(colorbar))
        required = colorbar->edge_offset_px + colorbar->plot_gap_px + colorbar->ramp_width_px +
                   colorbar->tick_length_px + colorbar->label_gap_px +
                   COLORBAR_TICK_TEXT_SIZE_PX + title_gap + title_lane;
    return fmaxf(reserve_px, required);
}


/**
 * Hide all derived visuals owned by a colorbar.
 *
 * @param colorbar the colorbar
 */
static void _colorbar_hide(DvzColorbar* colorbar)
{
    if (colorbar == NULL)
        return;
    if (colorbar->ramp_visual != NULL)
        dvz_visual_set_visible(colorbar->ramp_visual, false);
    if (colorbar->tick_visual != NULL)
        dvz_visual_set_visible(colorbar->tick_visual, false);
    if (colorbar->text_visual != NULL)
    {
        dvz_visual_set_visible(colorbar->text_visual, false);
        _text_visual_hide_glyphs(colorbar->text_visual);
    }
}



/**
 * Ensure one colorbar-derived visual is attached to the panel.
 *
 * @param colorbar the colorbar
 * @param visual the visual
 * @param role generated visual role
 * @return whether the visual is attached
 */
static bool _colorbar_attach_visual(
    DvzColorbar* colorbar, DvzVisual* visual, DvzGeneratedVisualRole role)
{
    ANN(colorbar);
    ANN(colorbar->panel);
    ANN(visual);
    return _scene_panel_add_generated_visual(colorbar->panel, visual, role, 0) == 0;
}



/**
 * Ensure derived ramp, tick, and text visuals exist for a colorbar.
 *
 * @param colorbar the colorbar
 * @return whether all derived visuals exist
 */
static bool _colorbar_ensure_visuals(DvzColorbar* colorbar)
{
    ANN(colorbar);
    if (colorbar->scene == NULL || colorbar->panel == NULL)
        return false;
    if (colorbar->ramp_visual == NULL)
    {
        colorbar->ramp_visual =
            dvz_primitive(colorbar->scene, DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0);
        if (colorbar->ramp_visual == NULL)
            return false;
        colorbar->ramp_visual->visible = false;
    }
    if (!_colorbar_attach_visual(
            colorbar, colorbar->ramp_visual, DVZ_GENERATED_VISUAL_COLORBAR_RAMP))
        return false;

    if (colorbar->tick_visual == NULL)
    {
        colorbar->tick_visual = dvz_segment(colorbar->scene, 0);
        if (colorbar->tick_visual == NULL)
            return false;
        colorbar->tick_visual->visible = false;
    }
    if (!_colorbar_attach_visual(
            colorbar, colorbar->tick_visual, DVZ_GENERATED_VISUAL_COLORBAR_MARKS))
        return false;

    if (colorbar->text_visual == NULL)
    {
        colorbar->text_visual =
            _scene_adornment_text_visual(colorbar->scene, colorbar->text_renderer);
        if (colorbar->text_visual == NULL)
            return false;
        colorbar->text_visual->visible = false;
    }
    return _colorbar_attach_visual(
        colorbar, colorbar->text_visual, DVZ_GENERATED_VISUAL_COLORBAR_TEXT);
}



/**
 * Append one text item to colorbar text arrays.
 *
 * @param colorbar the colorbar
 * @param label text label
 * @param x text position x in panel-local pixels
 * @param y text position y in panel-local pixels
 * @param anchor_x text anchor x
 * @param anchor_y text anchor y
 * @param size text size in pixels
 * @param angle text angle in radians
 */
static void _colorbar_append_text(
    DvzColorbar* colorbar, const char* label, float x, float y, float anchor_x, float anchor_y,
    float size, float angle, DvzColor color)
{
    ANN(colorbar);
    ANN(label);
    if (colorbar->text_count >= DVZ_SCENE_MAX_COLORBAR_TEXTS)
        return;
    uint32_t i = colorbar->text_count++;
    dvz_strlcpy(colorbar->text_labels[i], label, sizeof(colorbar->text_labels[i]));
    colorbar->text_positions[i][0] = x;
    colorbar->text_positions[i][1] = y;
    colorbar->text_positions[i][2] = 0.0f;
    colorbar->text_anchors[i][0] = anchor_x;
    colorbar->text_anchors[i][1] = anchor_y;
    colorbar->text_sizes[i] = size;
    colorbar->text_colors[i][0] = color.r;
    colorbar->text_colors[i][1] = color.g;
    colorbar->text_colors[i][2] = color.b;
    colorbar->text_colors[i][3] = color.a;
    colorbar->text_angles[i] = angle;
    // Plans assign individual tick markup after appending the label.
    colorbar->text_markup[i] =
        label == colorbar->title ? (uint8_t)colorbar->title_markup : DVZ_TEXT_MARKUP_PLAIN;
}



/**
 * Update the colorbar batched text visual.
 *
 * @param colorbar the colorbar
 */
static void _colorbar_update_text(DvzColorbar* colorbar)
{
    ANN(colorbar);
    if (colorbar->text_visual == NULL || colorbar->text_count == 0)
    {
        if (colorbar->text_visual != NULL)
            dvz_visual_set_visible(colorbar->text_visual, false);
        return;
    }
    if (_scene_adornment_text_visual_set_renderer(
            colorbar->text_visual, colorbar->text_renderer) != 0)
    {
        dvz_visual_set_visible(colorbar->text_visual, false);
        return;
    }
    const char* strings[DVZ_SCENE_MAX_COLORBAR_TEXTS] = {0};
    for (uint32_t i = 0; i < colorbar->text_count; i++)
        strings[i] = colorbar->text_labels[i];
    DvzVisualDataUpdate updates[5] = {
        {.attr_name = "position", .data = colorbar->text_positions,
         .item_count = colorbar->text_count},
        {.attr_name = "anchor", .data = colorbar->text_anchors,
         .item_count = colorbar->text_count},
        {.attr_name = "size", .data = colorbar->text_sizes, .item_count = colorbar->text_count},
        {.attr_name = "color", .data = colorbar->text_colors, .item_count = colorbar->text_count},
        {.attr_name = "angle", .data = colorbar->text_angles, .item_count = colorbar->text_count},
    };
    bool any_markup = false;
    for (uint32_t i = 0; i < colorbar->text_count; i++)
        any_markup = any_markup || colorbar->text_markup[i] != DVZ_TEXT_MARKUP_PLAIN;
    if (_scene_text_visual_set_markup(
            colorbar->text_visual, DVZ_TEXT_MARKUP_PLAIN,
            any_markup ? colorbar->text_markup : NULL, any_markup ? colorbar->text_count : 0) ==
            0 &&
        dvz_visual_set_strings(colorbar->text_visual, "text", strings, colorbar->text_count) == 0 &&
        dvz_visual_set_data_many(colorbar->text_visual, updates, 5) == 0)
    {
        dvz_visual_set_visible(colorbar->text_visual, true);
    }
    else
    {
        dvz_visual_set_visible(colorbar->text_visual, false);
    }
}


/**
 * Return the normalized position of one value in the scale domain.
 *
 * @param value data value
 * @param min domain minimum
 * @param max domain maximum
 * @return normalized position
 */
static double _colorbar_value_t(double value, double min, double max)
{
    double denom = max - min;
    if (fabs(denom) < COLORBAR_EPS)
        return 0.0;
    double t = (value - min) / denom;
    if (t < 0.0)
        t = 0.0;
    if (t > 1.0)
        t = 1.0;
    return t;
}



/** Map a body fraction to a location within the complete ramp, including both ends. */
static double _colorbar_plan_position(const DvzColorbar* bar, double position)
{
    const double t = (position + bar->low_fraction) / (1 + bar->low_fraction + bar->high_fraction);
    return bar->inverted ? 1 - t : t;
}


static double _colorbar_tick_position(const DvzColorbar* bar, uint32_t i, double min, double max)
{
    if (bar->rows == NULL)
        return _colorbar_value_t(bar->ticks[i], min, max);
    return _colorbar_plan_position(bar, bar->tick_positions[i]);
}


/**
 * Return how far the end tick labels of a panel's attached vertical colour bars pass the plot.
 *
 * Tick labels are centred on their ticks, so a tick within half a label height of a ramp end
 * puts its label past the plot top or bottom; the panel must reserve that overhang because
 * guide text is clipped to the panel. Positions come from the current plot rectangle, like the
 * measured axis overhang.
 *
 * @param panel the panel
 * @param out output overhang in unscaled logical pixels
 */
void _scene_panel_colorbar_overhang(DvzPanel* panel, DvzPanelReserve* out)
{
    ANN(out);
    *out = (DvzPanelReserve){0};
    if (panel == NULL)
        return;
    const float scale =
        _scene_scale_or_one(panel->figure != NULL ? panel->figure->user_scale : 1.0f);
    float plot_x = 0.0f;
    float plot_y = 0.0f;
    float plot_width = 0.0f;
    float plot_height = 0.0f;
    _scene_panel_plot_pixel_rect(panel, &plot_x, &plot_y, &plot_width, &plot_height);
    for (uint32_t i = 0; i < panel->colorbar_count; i++)
    {
        DvzColorbar* colorbar = panel->colorbars[i];
        if (colorbar == NULL || colorbar->panel != panel || colorbar->scale == NULL ||
            !colorbar->scale->has_domain ||
            colorbar->placement_mode != DVZ_COLORBAR_PLACEMENT_ATTACHED ||
            !_colorbar_anchor_supported(colorbar->anchor))
            continue;
        double min = colorbar->scale->has_view_range ? colorbar->scale->view_min :
                                                        colorbar->scale->domain_min;
        double max = colorbar->scale->has_view_range ? colorbar->scale->view_max :
                                                        colorbar->scale->domain_max;
        if (!isfinite(min) || !isfinite(max) || !(max > min))
            continue;
        // Position setters must not allocate derived visuals before the ordinary first-frame
        // realization: doing so changes initial font measurement and centred layout after reset.
        if (colorbar->title[0] != '\0' &&
            colorbar->title_position != DVZ_GUIDE_LABEL_POSITION_CENTRE &&
            colorbar->text_visual != NULL)
        {
            float title_w = 0.0f;
            float title_h = 0.0f;
            if (_text_visual_measure_markup(
                    panel->figure, colorbar->text_visual, colorbar->title, colorbar->title_markup,
                    COLORBAR_TITLE_TEXT_SIZE_PX, COLORBAR_TITLE_TEXT_SIZE_PX, &title_w, &title_h))
            {
                float span = _colorbar_vertical(colorbar) ? plot_height : plot_width;
                float remaining = fmaxf(0.0f, span - colorbar->edge_offset_px) / scale;
                float excess = fmaxf(0.0f, title_w - remaining);
                bool at_start = colorbar->title_position == DVZ_GUIDE_LABEL_POSITION_START;
                if (_colorbar_vertical(colorbar))
                {
                    if (at_start)
                        out->top_px = fmaxf(out->top_px, excess);
                    else
                        out->bottom_px = fmaxf(out->bottom_px, excess);
                }
                else
                {
                    if (at_start)
                        out->right_px = fmaxf(out->right_px, excess);
                    else
                        out->left_px = fmaxf(out->left_px, excess);
                }
            }
        }
        const bool vertical = _colorbar_vertical(colorbar);
        if (!vertical && colorbar->rows == NULL)
            continue;
        _colorbar_resolve_ticks(colorbar, min, max);
        const float span = vertical ? plot_height : plot_width;
        const float available = fmaxf(0.0f, span - 2.0f * colorbar->edge_offset_px);
        const float ramp = colorbar->rows == NULL ? available :
            (float)fmin(available, fmax(colorbar->min_length_px,
                                       available * colorbar->length_fraction));
        const float start = colorbar->edge_offset_px +
                            (available - ramp) * (float)colorbar->anchor_fraction;
        for (uint32_t k = 0; k < colorbar->tick_count && k < DVZ_SCENE_MAX_COLORBAR_TICKS; k++)
        {
            char label[DVZ_SCENE_LABEL_SIZE] = {0};
            _colorbar_tick_label(colorbar, k, colorbar->ticks[k], label, sizeof(label));
            float width = 0.0f;
            float height = 0.0f;
            _colorbar_label_box_px(colorbar, label, k, &width, &height);
            if (!(height > 0.0f))
                continue;
            float t = (float)_colorbar_tick_position(colorbar, k, min, max);
            // Positions include end lengths and inversion. Anchor is measured from
            // the bottom or left of the available plot span.
            const float distance = start + t * ramp;
            const float lo = distance / scale, hi = (span - distance) / scale;
            if (vertical)
            {
                out->top_px = fmaxf(out->top_px, 0.5f * height - hi);
                out->bottom_px = fmaxf(out->bottom_px, 0.5f * height - lo);
            }
            else
            {
                out->left_px = fmaxf(out->left_px, 0.5f * width - lo);
                out->right_px = fmaxf(out->right_px, 0.5f * width - hi);
            }
        }
    }
}



/** Emit exact flat rows and optional triangular or rectangular ends. */
static bool _colorbar_plan_ramp(
    DvzColorbar* bar, float width, float height, float x0, float y0, float x1, float y1)
{
    const uint32_t capacity = 6 * (bar->row_count + 2);
    float (*positions)[3] = dvz_calloc(capacity, sizeof(*positions));
    DvzColor* colors = dvz_calloc(capacity, sizeof(*colors));
    bool ok = false;
    if (positions == NULL || colors == NULL)
        goto cleanup;
    uint32_t count = 0;
    const bool vertical = _colorbar_vertical(bar);
    for (uint32_t i = 0; i < bar->row_count + 2; i++)
    {
        const bool low = i == bar->row_count;
        const bool high = i == bar->row_count + 1;
        if ((low && bar->low_fraction == 0) || (high && bar->high_fraction == 0))
            continue;
        const double a = low ? 0 : high ? 1 : bar->rows[i].edge;
        const double b = low ? -bar->low_fraction : high ? 1 + bar->high_fraction :
                                                            bar->rows[i + 1].edge;
        const DvzColor color = low ? bar->low_color : high ? bar->high_color : bar->rows[i].color;
        const bool tip = (low || high) && !bar->rectangular;
        const float across[] = {0, 1, tip ? 0.5f : 1, 0, 1, 0};
        const double along[] = {a, a, b, a, b, b};
        for (uint32_t j = 0; j < (tip ? 3u : 6u); j++)
        {
            float t = (float)_colorbar_plan_position(bar, along[j]);
            float x = x0 + (x1 - x0) * (vertical ? across[j] : t);
            float y = vertical ? y1 + (y0 - y1) * t : y0 + (y1 - y0) * across[j];
            _colorbar_pixel_to_visual(width, height, x, y, 0, positions[count]);
            colors[count++] = color;
        }
    }
    DvzVisualDataUpdate updates[2] = {
        {.attr_name = "position", .data = positions, .item_count = count},
        {.attr_name = "color", .data = colors, .item_count = count},
    };
    ok = dvz_visual_set_data_many(bar->ramp_visual, updates, 2) == 0;
cleanup:
    dvz_free(positions);
    dvz_free(colors);
    return ok;
}


/**
 * Update the fixed primitive ramp visual.
 *
 * @param colorbar the colorbar
 * @param width panel width in pixels
 * @param height panel height in pixels
 * @param ramp_x0 ramp left in pixels
 * @param ramp_y0 ramp top in pixels
 * @param ramp_x1 ramp right in pixels
 * @param ramp_y1 ramp bottom in pixels
 */
static void _colorbar_update_ramp(
    DvzColorbar* colorbar, float width, float height, float ramp_x0, float ramp_y0, float ramp_x1,
    float ramp_y1)
{
    ANN(colorbar);
    ANN(colorbar->ramp_visual);
    const uint32_t vertex_count = 6 * COLORBAR_RAMP_SEGMENTS;
    float positions[6 * COLORBAR_RAMP_SEGMENTS][3] = {{0}};
    DvzColor colors[6 * COLORBAR_RAMP_SEGMENTS] = {{0}};
    bool vertical = _colorbar_vertical(colorbar);
    for (uint32_t i = 0; i < COLORBAR_RAMP_SEGMENTS; i++)
    {
        double t0 = (double)i / (double)COLORBAR_RAMP_SEGMENTS;
        double t1 = (double)(i + 1u) / (double)COLORBAR_RAMP_SEGMENTS;
        float x0 = vertical ? ramp_x0 : ramp_x0 + (ramp_x1 - ramp_x0) * (float)t0;
        float x1 = vertical ? ramp_x1 : ramp_x0 + (ramp_x1 - ramp_x0) * (float)t1;
        float y0 = vertical ? ramp_y1 + (ramp_y0 - ramp_y1) * (float)t0 : ramp_y0;
        float y1 = vertical ? ramp_y1 + (ramp_y0 - ramp_y1) * (float)t1 : ramp_y1;
        uint8_t rgba0[4] = {0};
        uint8_t rgba1[4] = {0};
        (void)_scene_color_from_colormap(colorbar->scale->colormap, t0, rgba0);
        (void)_scene_color_from_colormap(colorbar->scale->colormap, t1, rgba1);
        const DvzColor color0 = dvz_color_rgba(rgba0[0], rgba0[1], rgba0[2], rgba0[3]);
        const DvzColor color1 = dvz_color_rgba(rgba1[0], rgba1[1], rgba1[2], rgba1[3]);
        uint32_t k = 6u * i;
        _colorbar_pixel_to_visual(width, height, x0, y0, 0.0f, positions[k + 0]);
        _colorbar_pixel_to_visual(width, height, x1, y0, 0.0f, positions[k + 1]);
        _colorbar_pixel_to_visual(width, height, x1, y1, 0.0f, positions[k + 2]);
        _colorbar_pixel_to_visual(width, height, x0, y0, 0.0f, positions[k + 3]);
        _colorbar_pixel_to_visual(width, height, x0, y1, 0.0f, positions[k + 4]);
        _colorbar_pixel_to_visual(width, height, x1, y1, 0.0f, positions[k + 5]);
        if (vertical)
        {
            colors[k + 0] = color0;
            colors[k + 1] = color0;
            colors[k + 2] = color1;
            colors[k + 3] = color0;
            colors[k + 4] = color1;
            colors[k + 5] = color1;
        }
        else
        {
            colors[k + 0] = color0;
            colors[k + 1] = color1;
            colors[k + 2] = color1;
            colors[k + 3] = color0;
            colors[k + 4] = color0;
            colors[k + 5] = color1;
        }
    }
    DvzVisualDataUpdate updates[2] = {
        {.attr_name = "position", .data = positions, .item_count = vertex_count},
        {.attr_name = "color", .data = colors, .item_count = vertex_count},
    };
    if (dvz_visual_set_data_many(colorbar->ramp_visual, updates, 2) == 0)
        dvz_visual_set_visible(colorbar->ramp_visual, true);
    else
        dvz_visual_set_visible(colorbar->ramp_visual, false);
}



/**
 * Update fixed tick segments and text labels.
 *
 * @param colorbar the colorbar
 * @param width panel width in pixels
 * @param height panel height in pixels
 * @param ramp_x0 ramp left in pixels
 * @param ramp_y0 ramp top in pixels
 * @param ramp_x1 ramp right in pixels
 * @param ramp_y1 ramp bottom in pixels
 * @param min scale minimum
 * @param max scale maximum
 */
static void _colorbar_update_ticks_and_text(
    DvzColorbar* colorbar, float width, float height, float ramp_x0, float ramp_y0, float ramp_x1,
    float ramp_y1, double min, double max, DvzColor foreground)
{
    ANN(colorbar);
    ANN(colorbar->tick_visual);
    colorbar->text_count = 0;
    float starts[DVZ_SCENE_MAX_COLORBAR_TICKS + 256 + 6][3] = {{0}};
    float ends[DVZ_SCENE_MAX_COLORBAR_TICKS + 256 + 6][3] = {{0}};
    DvzColor colors[DVZ_SCENE_MAX_COLORBAR_TICKS + 256 + 6] = {{0}};
    float widths[DVZ_SCENE_MAX_COLORBAR_TICKS + 256 + 6] = {0};
    uint32_t count = 0;
    bool vertical = _colorbar_vertical(colorbar);
    for (uint32_t i = 0; i < colorbar->tick_count + colorbar->minor_count; i++)
    {
        const bool minor = i >= colorbar->tick_count;
        const bool short_tick = minor || (colorbar->rows != NULL && colorbar->tick_is_minor[i]);
        const float tick_length =
            short_tick ? colorbar->minor_tick_length_px : colorbar->tick_length_px;
        double t = minor ? _colorbar_plan_position(
                               colorbar, colorbar->minor_positions[i - colorbar->tick_count]) :
                           _colorbar_tick_position(colorbar, i, min, max);
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        float label_x = 0.0f;
        float label_y = 0.0f;
        float anchor_x = 0.5f;
        float anchor_y = 0.5f;
        if (vertical)
        {
            float y = ramp_y1 + (ramp_y0 - ramp_y1) * (float)t;
            if (colorbar->anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT)
            {
                x0 = ramp_x0 - tick_length;
                x1 = ramp_x0;
                label_x = x0 - colorbar->label_gap_px;
                anchor_x = 1.0f;
            }
            else
            {
                x0 = ramp_x1;
                x1 = ramp_x1 + tick_length;
                label_x = x1 + colorbar->label_gap_px;
                anchor_x = 0.0f;
            }
            y0 = y1 = label_y = y;
        }
        else
        {
            float x = ramp_x0 + (ramp_x1 - ramp_x0) * (float)t;
            if (colorbar->anchor == DVZ_SCENE_ANCHOR_PANEL_TOP)
            {
                y0 = ramp_y0 - tick_length;
                y1 = ramp_y0;
                label_y = y0 - colorbar->label_gap_px;
                anchor_y = 1.0f;
            }
            else
            {
                y0 = ramp_y1;
                y1 = ramp_y1 + tick_length;
                label_y = y1 + colorbar->label_gap_px;
                anchor_y = 0.0f;
            }
            x0 = x1 = label_x = x;
        }
        _colorbar_pixel_to_visual(width, height, x0, y0, 0.0f, starts[count]);
        _colorbar_pixel_to_visual(width, height, x1, y1, 0.0f, ends[count]);
        colors[count] = foreground;
        widths[count] = short_tick ? colorbar->minor_tick_width_px : COLORBAR_TICK_WIDTH_PX;

        count++;
        if (minor)
            continue;
        char label[DVZ_SCENE_LABEL_SIZE] = {0};
        _colorbar_tick_label(colorbar, i, colorbar->ticks[i], label, sizeof(label));
        _colorbar_append_text(
            colorbar, label, label_x, label_y, anchor_x, anchor_y,
            short_tick ? colorbar->minor_tick_label_size_px : COLORBAR_TICK_TEXT_SIZE_PX,
            0.0f, foreground);
        if (colorbar->rows != NULL)
            colorbar->text_markup[colorbar->text_count - 1] = colorbar->tick_markup[i];
    }
    // A continuous outline keeps pale or transparent end rows visible against the canvas.
    if (colorbar->rows != NULL)
    {
        const double low = -colorbar->low_fraction;
        const double high = 1 + colorbar->high_fraction;
        const double a = colorbar->rectangular ? low : 0;
        const double b = colorbar->rectangular ? high : 1;
        const double along[] = {a, low, a, b, high, b, a};
        const float across[] = {0, 0.5f, 1, 1, 0.5f, 0, 0};
        for (uint32_t i = 0; i < 6; i++)
        {
            if ((i == 1 && a == low) || (i == 4 && b == high))
                continue;
            uint32_t end = i + (((i == 0 && a == low) || (i == 3 && b == high)) ? 2 : 1);
            for (uint32_t j = 0; j < 2; j++)
            {
                const uint32_t k = j == 0 ? i : end;
                const float t = (float)_colorbar_plan_position(colorbar, along[k]);
                float x = ramp_x0 + (ramp_x1 - ramp_x0) * (vertical ? across[k] : t);
                float y = vertical ? ramp_y1 + (ramp_y0 - ramp_y1) * t :
                                     ramp_y0 + (ramp_y1 - ramp_y0) * across[k];
                _colorbar_pixel_to_visual(
                    width, height, x, y, 0, j == 0 ? starts[count] : ends[count]);
            }
            colors[count] = foreground;
            widths[count++] = COLORBAR_TICK_WIDTH_PX;
        }
    }
    if (count > 0)
    {
        DvzVisualDataUpdate updates[4] = {
            {.attr_name = "position_start", .data = starts, .item_count = count},
            {.attr_name = "position_end", .data = ends, .item_count = count},
            {.attr_name = "color", .data = colors, .item_count = count},
            {.attr_name = "stroke_width_px", .data = widths, .item_count = count},
        };
        if (dvz_visual_set_data_many(colorbar->tick_visual, updates, 4) == 0)
            dvz_visual_set_visible(colorbar->tick_visual, true);
        else
            dvz_visual_set_visible(colorbar->tick_visual, false);
    }
    else
    {
        dvz_visual_set_visible(colorbar->tick_visual, false);
    }
}



/**
 * Append the colorbar title to the text batch.
 *
 * @param colorbar the colorbar
 * @param width panel width in pixels
 * @param height panel height in pixels
 * @param ramp_x0 ramp left in pixels
 * @param ramp_y0 ramp top in pixels
 * @param ramp_x1 ramp right in pixels
 * @param ramp_y1 ramp bottom in pixels
 */
static void _colorbar_update_title(
    DvzColorbar* colorbar, float width, float height, float ramp_x0, float ramp_y0, float ramp_x1,
    float ramp_y1, DvzColor foreground)
{
    ANN(colorbar);
    if (colorbar->title[0] == '\0')
        return;
    bool vertical = _colorbar_vertical(colorbar);
    float half_title = 0.5f * _colorbar_title_lane(colorbar);
    float title_fraction = colorbar->title_position == DVZ_GUIDE_LABEL_POSITION_START ? 0.0f
                           : colorbar->title_position == DVZ_GUIDE_LABEL_POSITION_END ? 1.0f
                                                                                      : 0.5f;
    if (vertical)
    {
        float label_width = 0.0f;
        for (uint32_t i = 0; i < colorbar->tick_count && i < DVZ_SCENE_MAX_COLORBAR_TICKS; i++)
        {
            char label[DVZ_SCENE_LABEL_SIZE] = {0};
            _colorbar_tick_label(colorbar, i, colorbar->ticks[i], label, sizeof(label));
            label_width = fmaxf(label_width, _colorbar_label_width_px(colorbar, label, i));
        }
        float x = 0.0f;
        if (colorbar->anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT)
        {
            x = ramp_x0 - colorbar->tick_length_px - colorbar->label_gap_px - label_width -
                COLORBAR_TITLE_GAP_PX - half_title;
            x = fmaxf(x, colorbar->edge_offset_px + half_title);
        }
        else
        {
            x = ramp_x1 + colorbar->tick_length_px + colorbar->label_gap_px + label_width +
                COLORBAR_TITLE_GAP_PX + half_title;
            x = fminf(x, width - colorbar->edge_offset_px -
                             half_title);
        }
        float y = title_fraction == 0.5f ? 0.5f * (ramp_y0 + ramp_y1)
                                         : ramp_y1 - title_fraction * (ramp_y1 - ramp_y0);
        // The physical anchor stays put when reversing the glyph-local reading direction.
        bool reverse = colorbar->title_direction == DVZ_COLORBAR_TITLE_DIRECTION_REVERSE;
        float anchor = reverse ? 1.0f - title_fraction : title_fraction;
        float angle = reverse ? -COLORBAR_TITLE_VERTICAL_ANGLE : COLORBAR_TITLE_VERTICAL_ANGLE;
        _colorbar_append_text(
            colorbar, colorbar->title, x, y, anchor, 0.5f, COLORBAR_TITLE_TEXT_SIZE_PX, angle,
            foreground);
    }
    else
    {
        float x = title_fraction == 0.5f ? 0.5f * (ramp_x0 + ramp_x1)
                                         : ramp_x0 + title_fraction * (ramp_x1 - ramp_x0);
        float y = 0.0f;
        float anchor_y = 0.5f;
        if (colorbar->anchor == DVZ_SCENE_ANCHOR_PANEL_TOP)
        {
            y = ramp_y0 - colorbar->tick_length_px - colorbar->label_gap_px -
                COLORBAR_TICK_TEXT_SIZE_PX - COLORBAR_TITLE_GAP_PX -
                half_title;
            y = fmaxf(y, colorbar->edge_offset_px + half_title);
        }
        else
        {
            y = ramp_y1 + colorbar->tick_length_px + colorbar->label_gap_px +
                COLORBAR_TICK_TEXT_SIZE_PX + COLORBAR_TITLE_GAP_PX +
                half_title;
            y = fminf(y, height - colorbar->edge_offset_px -
                             half_title);
        }
        _colorbar_append_text(
            colorbar, colorbar->title, x, y, title_fraction, anchor_y, COLORBAR_TITLE_TEXT_SIZE_PX,
            0.0f, foreground);
    }
}


/**
 * Resolve an anchored detached placement rectangle to panel-local pixels.
 *
 * @param colorbar the colorbar
 * @param panel_x panel x origin in figure pixels
 * @param panel_y panel y origin in figure pixels
 * @param panel_width panel width in pixels
 * @param panel_height panel height in pixels
 * @param out output rectangle as x0, y0, x1, y1 in panel-local pixels
 */
static void _colorbar_detached_rect(
    const DvzColorbar* colorbar, float panel_x, float panel_y, float panel_width,
    float panel_height, float out[4])
{
    ANN(colorbar);
    ANN(out);
    DvzPlacement placement = colorbar->placement;
    float width = _colorbar_positive_or_default(
        placement.width_px, _colorbar_vertical(colorbar) ? colorbar->ramp_width_px :
                                                           fmaxf(1.0f, panel_width));
    float height = _colorbar_positive_or_default(
        placement.height_px, _colorbar_vertical(colorbar) ? fmaxf(1.0f, panel_height) :
                                                            colorbar->ramp_width_px);
    placement.width_px = width;
    placement.height_px = height;

    DvzRect panel_rect = {.x = panel_x, .y = panel_y, .width = panel_width, .height = panel_height};
    DvzRect figure_rect = {.x = 0.0f, .y = 0.0f, .width = panel_width, .height = panel_height};
    if (colorbar->panel != NULL && colorbar->panel->figure != NULL)
    {
        figure_rect.width = colorbar->panel->figure->width > 0 ?
                                (float)colorbar->panel->figure->width :
                                panel_width;
        figure_rect.height = colorbar->panel->figure->height > 0 ?
                                 (float)colorbar->panel->figure->height :
                                 panel_height;
    }
    DvzRect rect = {0};
    if (!dvz_placement_resolve(&placement, &panel_rect, &figure_rect, &rect))
        rect = (DvzRect){0.0f, 0.0f, width, height};
    out[0] = rect.x;
    out[1] = rect.y;
    out[2] = rect.x + rect.width;
    out[3] = rect.y + rect.height;
}



/**
 * Resolve the color ramp rectangle to panel-local pixels.
 *
 * @param colorbar the colorbar
 * @param panel_x panel x origin in figure pixels
 * @param panel_y panel y origin in figure pixels
 * @param panel_width panel width in pixels
 * @param panel_height panel height in pixels
 * @param out output ramp rectangle as x0, y0, x1, y1 in panel-local pixels
 */
static void _colorbar_ramp_rect(
    const DvzColorbar* colorbar, float panel_x, float panel_y, float panel_width,
    float panel_height, float out[4])
{
    ANN(colorbar);
    ANN(out);
    if (colorbar->placement_mode == DVZ_COLORBAR_PLACEMENT_DETACHED)
    {
        float rect[4] = {0};
        _colorbar_detached_rect(colorbar, panel_x, panel_y, panel_width, panel_height, rect);
        if (_colorbar_vertical(colorbar))
        {
            out[0] = rect[0];
            out[1] = rect[1];
            out[2] = fminf(rect[2], rect[0] + colorbar->ramp_width_px);
            out[3] = rect[3];
        }
        else
        {
            out[0] = rect[0];
            out[1] = rect[1];
            out[2] = rect[2];
            out[3] = fminf(rect[3], rect[1] + colorbar->ramp_width_px);
        }
        return;
    }

    float plot_x = 0.0f;
    float plot_y = 0.0f;
    float plot_width = 0.0f;
    float plot_height = 0.0f;
    _scene_panel_plot_pixel_rect(
        colorbar->panel, &plot_x, &plot_y, &plot_width, &plot_height);
    plot_x -= panel_x;
    plot_y -= panel_y;

    // An attached ramp starts outside the axis guide on its side (primary, twin or secondary),
    // like the panel title: the panel reserves both bands, so the guide keeps its own.
    const DvzPanel* panel = colorbar->panel;
    const float scale =
        _scene_scale_or_one(panel->figure != NULL ? panel->figure->user_scale : 1.0f);
    const bool vertical = _colorbar_vertical(colorbar);
    const DvzAxisSide side =
        vertical ? (colorbar->anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT ? DVZ_AXIS_SIDE_LEFT :
                                                                       DVZ_AXIS_SIDE_RIGHT) :
                   (colorbar->anchor == DVZ_SCENE_ANCHOR_PANEL_TOP ? DVZ_AXIS_SIDE_TOP :
                                                                      DVZ_AXIS_SIDE_BOTTOM);
    const float gap =
        colorbar->plot_gap_px + _axis_side_band_px(_scene_panel_axis_on_side(panel, side)) * scale;

    if (vertical)
    {
        if (colorbar->anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT)
        {
            out[2] = plot_x - gap;
            out[0] = out[2] - colorbar->ramp_width_px;
        }
        else
        {
            out[0] = plot_x + plot_width + gap;
            out[2] = out[0] + colorbar->ramp_width_px;
        }
        out[1] = plot_y + colorbar->edge_offset_px;
        out[3] = plot_y + plot_height - colorbar->edge_offset_px;
    }
    else
    {
        out[0] = plot_x + colorbar->edge_offset_px;
        out[2] = plot_x + plot_width - colorbar->edge_offset_px;
        if (colorbar->anchor == DVZ_SCENE_ANCHOR_PANEL_TOP)
        {
            out[3] = plot_y - gap;
            out[1] = out[3] - colorbar->ramp_width_px;
        }
        else
        {
            out[1] = plot_y + plot_height + gap;
            out[3] = out[1] + colorbar->ramp_width_px;
        }
    }
}


/**
 * Rebuild the derived visuals for one retained colorbar.
 *
 * @param colorbar the colorbar
 * @param report optional diagnostic report
 */
static void _colorbar_update_visuals(DvzColorbar* colorbar, DvzDiagnosticReport* report)
{
    ANN(colorbar);
    colorbar->body_rect_px = (DvzRect){0};
    if (colorbar->scene == NULL || colorbar->panel == NULL || colorbar->scale == NULL)
        return;
    if (colorbar->placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED &&
        !_colorbar_anchor_supported(colorbar->anchor))
    {
        _colorbar_fail(
            colorbar, report,
            "attached colorbar anchor must be a panel edge");
        return;
    }
    if (colorbar->placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED &&
        !_colorbar_anchor_matches_orientation(colorbar->orientation, colorbar->anchor))
    {
        _colorbar_fail(colorbar, report, "attached colorbar anchor must match its orientation");
        return;
    }
    if (colorbar->plan_stale)
    {
        _colorbar_fail(colorbar, report, "colorbar plan requires refresh after scale change");
        return;
    }
    if (colorbar->scale->kind != DVZ_SCALE_CONTINUOUS)
    {
        _colorbar_fail(
            colorbar, report, "categorical colorbar rendering is unsupported; use a legend");
        return;
    }
    double min = colorbar->scale->has_view_range ? colorbar->scale->view_min :
                                                    colorbar->scale->domain_min;
    double max = colorbar->scale->has_view_range ? colorbar->scale->view_max :
                                                    colorbar->scale->domain_max;
    if (!colorbar->scale->has_domain || !isfinite(min) || !isfinite(max) || !(max > min))
    {
        _colorbar_fail(
            colorbar, report, "colorbar scale domain must be finite and increasing");
        return;
    }
    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_rect(colorbar->panel, &panel_x, &panel_y, &width, &height);
    (void)panel_x;
    (void)panel_y;
    if (!(width > 0.0f) || !(height > 0.0f) || !isfinite(width) || !isfinite(height))
    {
        colorbar->realized_panel_width = 0.0f;
        colorbar->realized_panel_height = 0.0f;
        _colorbar_hide(colorbar);
        return;
    }
    colorbar->realized_panel_width = width;
    colorbar->realized_panel_height = height;
    if (!_colorbar_ensure_visuals(colorbar))
    {
        _colorbar_hide(colorbar);
        return;
    }

    float ramp[4] = {0};
    _colorbar_ramp_rect(colorbar, panel_x, panel_y, width, height, ramp);
    if (colorbar->rows != NULL && colorbar->placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED)
    {
        const uint32_t axis = _colorbar_vertical(colorbar) ? 1 : 0;
        const double span = ramp[axis + 2] - ramp[axis];
        const double length =
            fmin(span, fmax(colorbar->min_length_px, colorbar->length_fraction * span));
        const double anchor = colorbar->anchor_fraction;
        ramp[axis] += (float)((span - length) * (axis == 1 ? 1 - anchor : anchor));
        ramp[axis + 2] = ramp[axis] + (float)length;
    }
    float ramp_x0 = ramp[0];
    float ramp_y0 = ramp[1];
    float ramp_x1 = ramp[2];
    float ramp_y1 = ramp[3];
    if (ramp_x0 < 0.0f || ramp_y0 < 0.0f || ramp_x1 > width || ramp_y1 > height ||
        ramp_x1 <= ramp_x0 || ramp_y1 <= ramp_y0)
    {
        _colorbar_fail(colorbar, report, "panel is too small for deterministic colorbar layout");
        return;
    }

    _colorbar_resolve_ticks(colorbar, min, max);
    const DvzColor foreground = _colorbar_foreground_color(colorbar);
    if (colorbar->rows == NULL)
        _colorbar_update_ramp(colorbar, width, height, ramp_x0, ramp_y0, ramp_x1, ramp_y1);
    else if (_colorbar_plan_ramp(colorbar, width, height, ramp_x0, ramp_y0, ramp_x1, ramp_y1))
        dvz_visual_set_visible(colorbar->ramp_visual, true);
    else
    {
        _colorbar_fail(colorbar, report, "colorbar plan allocation or upload failed");
        return;
    }
    _colorbar_update_ticks_and_text(
        colorbar, width, height, ramp_x0, ramp_y0, ramp_x1, ramp_y1, min, max, foreground);
    _colorbar_update_title(colorbar, width, height, ramp_x0, ramp_y0, ramp_x1, ramp_y1, foreground);
    _colorbar_update_text(colorbar);
    float a = (float)_colorbar_plan_position(colorbar, 0);
    float b = (float)_colorbar_plan_position(colorbar, 1);
    float dx = ramp_x1 - ramp_x0, dy = ramp_y1 - ramp_y0;
    colorbar->body_rect_px =
        _colorbar_vertical(colorbar) ?
            (DvzRect){ramp_x0, ramp_y0 + dy * (1 - fmaxf(a, b)), dx, dy * fabsf(a - b)} :
            (DvzRect){ramp_x0 + dx * fminf(a, b), ramp_y0, dx * fabsf(a - b), dy};
    colorbar->dirty = false;
}



/**
 * Return whether one retained colorbar needs its derived visuals rebuilt.
 *
 * @param colorbar the colorbar
 * @return whether the colorbar visual payloads need rebuilding
 */
static bool _colorbar_needs_visual_update(const DvzColorbar* colorbar)
{
    ANN(colorbar);
    if (colorbar->dirty || colorbar->ramp_visual == NULL || colorbar->tick_visual == NULL ||
        colorbar->text_visual == NULL)
    {
        return true;
    }
    if (colorbar->panel == NULL)
        return false;

    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_rect(colorbar->panel, &panel_x, &panel_y, &width, &height);
    (void)panel_x;
    (void)panel_y;
    if (!(width > 0.0f) || !(height > 0.0f) || !isfinite(width) || !isfinite(height))
        return true;
    return fabsf(width - colorbar->realized_panel_width) > COLORBAR_LAYOUT_EPS ||
           fabsf(height - colorbar->realized_panel_height) > COLORBAR_LAYOUT_EPS;
}





/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the default colorbar descriptor.
 *
 * @return default colorbar descriptor
 */
DvzColorbarDesc dvz_colorbar_desc(void)
{
    return (DvzColorbarDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzColorbarDesc),
        .placement_mode = DVZ_COLORBAR_PLACEMENT_ATTACHED,
        .orientation = DVZ_COLORBAR_ORIENTATION_VERTICAL,
        .text_renderer = DVZ_TEXT_RENDERER_MSDF_ATLAS,
        .placement =
            (DvzPlacement){
                .space = DVZ_PLACEMENT_SPACE_PANEL,
                .horizontal_anchor = DVZ_HORIZONTAL_ANCHOR_LEFT,
                .vertical_anchor = DVZ_VERTICAL_ANCHOR_TOP,
            },
    };
}


/**
 * Return the default explicit colorbar tick descriptor.
 *
 * @return default explicit colorbar tick descriptor
 */
DvzColorbarTicks dvz_colorbar_ticks(void)
{
    return (DvzColorbarTicks){DVZ_STRUCT_INIT_FIELDS(DvzColorbarTicks)};
}


/** Return the realized panel-local body, omitting both end patches. */
bool dvz_colorbar_body_rect_px(const DvzColorbar* colorbar, DvzRect* out_rect)
{
    if (colorbar == NULL || out_rect == NULL || colorbar->panel == NULL || colorbar->plan_stale ||
        _colorbar_needs_visual_update(colorbar) || !(colorbar->body_rect_px.width > 0) ||
        !(colorbar->body_rect_px.height > 0))
        return false;
    *out_rect = colorbar->body_rect_px;
    return true;
}


/** Initialize the exact colorbar plan descriptor. */
DvzColorbarPlan dvz_colorbar_plan(void)
{
    DvzColorbarPlan plan = {DVZ_STRUCT_INIT_FIELDS(DvzColorbarPlan)};
    plan.minor_tick_length_px = 3.0f;
    plan.minor_tick_width_px = 0.8f;
    plan.minor_tick_label_size_px = 8.0f;
    plan.length_fraction = 1;
    plan.anchor_fraction = 0.5;
    return plan;
}


static bool _colorbar_plan_valid(const DvzColorbarPlan* plan)
{
    if (!DVZ_STRUCT_VALID(plan, DvzColorbarPlan, 0u) || plan->count == 0 ||
        !(plan->minor_tick_length_px > 0 && isfinite(plan->minor_tick_length_px)) ||
        !(plan->minor_tick_width_px > 0 && isfinite(plan->minor_tick_width_px)) ||
        !(plan->minor_tick_label_size_px > 0 && isfinite(plan->minor_tick_label_size_px)) ||
        !(plan->length_fraction > 0 && plan->length_fraction <= 1) ||
        !(plan->anchor_fraction >= 0 && plan->anchor_fraction <= 1) ||
        !isfinite(plan->min_length_px) || plan->min_length_px < 0 ||
        plan->count > 65536 || plan->edges == NULL || plan->colors == NULL ||
        plan->edges[0] != 0 || plan->edges[plan->count] != 1 ||
        !isfinite(plan->low_fraction) || !isfinite(plan->high_fraction) ||
        plan->low_fraction < 0 || plan->high_fraction < 0 ||
        !isfinite(1 + plan->low_fraction + plan->high_fraction) ||
        (plan->tick_count > 0 && plan->tick_positions == NULL) ||
        plan->minor_count > 256 || (plan->minor_count > 0 && plan->minor_positions == NULL))
        return false;
    DvzColorbarTicks ticks = dvz_colorbar_ticks();
    ticks.count = plan->tick_count;
    ticks.values = plan->tick_values;
    ticks.labels = plan->tick_labels;
    if (!_colorbar_ticks_validate(&ticks))
        return false;
    for (uint32_t i = 0; i < plan->count; i++)
        if (!(plan->edges[i] < plan->edges[i + 1]))
            return false;
    for (uint32_t i = 0; i < plan->tick_count; i++)
    {
        double t = plan->tick_positions[i];
        if (!(t >= 0 && t <= 1) ||
            (plan->tick_is_minor != NULL && plan->tick_is_minor[i] > 1) ||
            (plan->tick_markup != NULL &&
             (plan->tick_labels == NULL || plan->tick_markup[i] > DVZ_TEXT_MARKUP_MATHTEXT)))
            return false;
    }
    for (uint32_t i = 0; i < plan->minor_count; i++)
        if (!(plan->minor_positions[i] >= 0 && plan->minor_positions[i] <= 1))
            return false;
    return true;
}


/** Copy all source arrays before publishing a new plan to the retained colorbar. */
DvzResult dvz_colorbar_set_plan(DvzColorbar* colorbar, const DvzColorbarPlan* plan)
{
    if (colorbar == NULL || colorbar->scene == NULL)
        return DVZ_ERROR;
    if (plan == NULL)
    {
        dvz_free(colorbar->rows);
        colorbar->rows = NULL;
        colorbar->row_count = 0;
        colorbar->plan_stale = false;
        colorbar->minor_count = 0;
        colorbar->low_fraction = colorbar->high_fraction = 0;
        colorbar->inverted = false;
        return dvz_colorbar_clear_ticks(colorbar);
    }
    if (!_colorbar_plan_valid(plan))
        return DVZ_ERROR;
    DvzColorbarRow* rows = dvz_calloc(plan->count + 1, sizeof(DvzColorbarRow));
    if (rows == NULL)
        return DVZ_ERROR;
    for (uint32_t i = 0; i < plan->count; i++)
        rows[i] = (DvzColorbarRow){plan->edges[i], plan->colors[i]};
    rows[plan->count].edge = 1;
    dvz_free(colorbar->rows);
    colorbar->rows = rows;
    colorbar->row_count = plan->count;
    colorbar->plan_stale = false;
    colorbar->low_fraction = plan->low_fraction;
    colorbar->high_fraction = plan->high_fraction;
    colorbar->low_color = plan->low_color;
    colorbar->high_color = plan->high_color;
    colorbar->rectangular = plan->rectangular;
    colorbar->inverted = plan->inverted;
    colorbar->minor_tick_length_px = plan->minor_tick_length_px;
    colorbar->minor_tick_width_px = plan->minor_tick_width_px;
    colorbar->minor_tick_label_size_px = plan->minor_tick_label_size_px;
    colorbar->length_fraction = plan->length_fraction;
    colorbar->anchor_fraction = plan->anchor_fraction;
    colorbar->min_length_px = plan->min_length_px;
    colorbar->explicit_ticks_enabled = true;
    colorbar->explicit_tick_count = plan->tick_count;
    colorbar->explicit_tick_labels_set = plan->tick_labels != NULL;
    for (uint32_t i = 0; i < plan->tick_count; i++)
    {
        colorbar->explicit_ticks[i] = plan->tick_values[i];
        colorbar->tick_positions[i] = plan->tick_positions[i];
        colorbar->tick_is_minor[i] = plan->tick_is_minor != NULL && plan->tick_is_minor[i];
        colorbar->tick_markup[i] =
            plan->tick_markup != NULL ? plan->tick_markup[i] : DVZ_TEXT_MARKUP_PLAIN;
        if (plan->tick_labels != NULL)
            dvz_strlcpy(colorbar->explicit_tick_labels[i], plan->tick_labels[i], DVZ_SCENE_LABEL_SIZE);
    }
    colorbar->minor_count = plan->minor_count;
    for (uint32_t i = 0; i < plan->minor_count; i++)
        colorbar->minor_positions[i] = plan->minor_positions[i];
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}


/**
 * Create a panel-attached colorbar bound to a scale.
 *
 * @param panel the panel
 * @param scale the scale
 * @param desc the colorbar descriptor, or NULL for defaults
 * @return the colorbar, or NULL on allocation failure
 */
DvzColorbar* dvz_colorbar(DvzPanel* panel, DvzScale* scale, const DvzColorbarDesc* desc)
{
    ANN(panel);
    ANN(scale);
    if (!_colorbar_desc_validate(desc))
        return NULL;
    DvzColorbarDesc resolved = desc != NULL ? *desc : dvz_colorbar_desc();
    if (panel->figure == NULL || panel->figure->scene == NULL)
    {
        log_error("cannot create a colorbar on a detached panel");
        return NULL;
    }
    DvzScene* scene = panel->figure->scene;
    if (scale->scene != scene)
    {
        log_error("cannot attach a scale from a different scene to a panel colorbar");
        return NULL;
    }
    DvzColorbarPlacementMode placement_mode = resolved.placement_mode;
    DvzColorbarOrientation orientation = resolved.orientation;
    DvzSceneAnchor anchor = resolved.anchor != DVZ_SCENE_ANCHOR_NONE ?
                                resolved.anchor :
                                _colorbar_default_anchor(orientation);
    if (placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED && !_colorbar_anchor_supported(anchor))
    {
        log_error("attached colorbar anchor must be a panel edge");
        return NULL;
    }
    if (placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED &&
        !_colorbar_anchor_matches_orientation(orientation, anchor))
    {
        log_error("attached colorbar anchor must match its orientation");
        return NULL;
    }
    if (scale->kind != DVZ_SCALE_CONTINUOUS)
    {
        log_error("categorical colorbar rendering is unsupported; use a legend");
        return NULL;
    }
    if (scene->colorbar_count >= DVZ_SCENE_MAX_COLORBARS)
    {
        log_error("maximum colorbar count reached");
        return NULL;
    }
    if (panel->colorbar_count >= DVZ_SCENE_MAX_PANEL_COLORBARS)
    {
        log_error("maximum panel colorbar count reached");
        return NULL;
    }
    DvzColorbar* colorbar = &scene->colorbars[scene->colorbar_count++];
    dvz_memset(colorbar, sizeof(DvzColorbar), 0, sizeof(DvzColorbar));
    colorbar->scene = scene;
    colorbar->id = _scene_next_id(scene);
    colorbar->panel = panel;
    colorbar->scale = scale;
    colorbar->placement_mode = placement_mode;
    colorbar->orientation = orientation;
    colorbar->anchor = anchor;
    colorbar->flags = resolved.colorbar_flags;
    colorbar->reserve_px = _colorbar_positive_or_default(
        resolved.reserve_px, _colorbar_default_reserve_px(orientation));
    colorbar->ramp_width_px = _colorbar_positive_or_default(
        resolved.ramp_width_px, COLORBAR_RAMP_THICKNESS_PX);
    colorbar->edge_offset_px =
        _colorbar_positive_or_default(resolved.edge_offset_px, COLORBAR_EDGE_OFFSET_PX);
    colorbar->plot_gap_px =
        _colorbar_positive_or_default(resolved.plot_gap_px, COLORBAR_PLOT_GAP_PX);
    colorbar->tick_length_px = _colorbar_positive_or_default(
        resolved.tick_length_px, COLORBAR_TICK_LENGTH_PX);
    colorbar->label_gap_px =
        _colorbar_positive_or_default(resolved.label_gap_px, COLORBAR_LABEL_GAP_PX);
    colorbar->text_renderer = _scene_adornment_text_renderer(
        resolved.text_renderer != 0 ? resolved.text_renderer : DVZ_TEXT_RENDERER_MSDF_ATLAS);
    colorbar->placement = resolved.placement;
    if (resolved.title != NULL)
        dvz_strlcpy(colorbar->title, resolved.title, sizeof(colorbar->title));
    colorbar->dirty = true;
    colorbar->version = 1;
    panel->colorbars[panel->colorbar_count++] = colorbar;
    _colorbar_apply_auto_reserve(colorbar);
    return colorbar;
}


DvzId dvz_colorbar_id(const DvzColorbar* colorbar)
{
    return colorbar != NULL && colorbar->scene != NULL ? colorbar->id : DVZ_ID_NONE;
}



/**
 * Destroy a colorbar.
 *
 * @param colorbar the colorbar
 */
void dvz_colorbar_destroy(DvzColorbar* colorbar)
{
    if (colorbar == NULL)
        return;
    _colorbar_hide(colorbar);
    DvzPanel* panel = colorbar->panel;
    if (colorbar->panel != NULL)
    {
        for (uint32_t i = 0; i < panel->colorbar_count; i++)
        {
            if (panel->colorbars[i] != colorbar)
                continue;
            for (uint32_t j = i + 1; j < panel->colorbar_count; j++)
                panel->colorbars[j - 1] = panel->colorbars[j];
            panel->colorbars[panel->colorbar_count - 1] = NULL;
            panel->colorbar_count--;
            break;
        }
        _scene_panel_refresh_colorbar_reserve(panel);
    }
    dvz_free(colorbar->rows);
    colorbar->rows = NULL;
    colorbar->scene = NULL;
    colorbar->panel = NULL;
    colorbar->scale = NULL;
    colorbar->has_format = false;
    colorbar->explicit_ticks_enabled = false;
    colorbar->explicit_tick_labels_set = false;
    colorbar->explicit_tick_count = 0;
    colorbar->dirty = false;
    colorbar->ramp_visual = NULL;
    colorbar->tick_visual = NULL;
    colorbar->text_visual = NULL;
}



/**
 * Override formatting policy on a colorbar.
 *
 * @param colorbar the colorbar
 * @param format the format descriptor, or NULL to clear the override
 */
DvzResult dvz_colorbar_set_format(DvzColorbar* colorbar, const DvzFormatDesc* format)
{
    ANN(colorbar);
    if (!_scene_format_desc_validate(format))
        return DVZ_ERROR;
    colorbar->has_format = format != NULL;
    _scene_format_state_copy(&colorbar->format, format);
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}



/**
 * Set the colorbar orientation.
 *
 * @param colorbar the colorbar
 * @param orientation the orientation
 */
DvzResult dvz_colorbar_set_orientation(DvzColorbar* colorbar, DvzColorbarOrientation orientation)
{
    ANN(colorbar);
    if (colorbar->title_direction == DVZ_COLORBAR_TITLE_DIRECTION_REVERSE &&
        orientation != DVZ_COLORBAR_ORIENTATION_VERTICAL)
        return DVZ_ERROR;
    if (colorbar->orientation == orientation)
        return DVZ_OK;
    colorbar->orientation = orientation;
    colorbar->reserve_px = _colorbar_default_reserve_px(orientation);
    if (!_colorbar_anchor_matches_orientation(orientation, colorbar->anchor))
        colorbar->anchor = _colorbar_default_anchor(orientation);
    _colorbar_apply_auto_reserve(colorbar);
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}



/**
 * Set the panel-edge colorbar anchor.
 *
 * @param colorbar the colorbar
 * @param anchor the panel-edge anchor
 * @return DVZ_OK when the anchor was accepted, DVZ_ERROR on error
 */
DvzResult dvz_colorbar_set_anchor(DvzColorbar* colorbar, DvzSceneAnchor anchor)
{
    ANN(colorbar);
    if (!_colorbar_anchor_supported(anchor))
    {
        log_error("attached colorbar anchor must be a panel edge");
        return DVZ_ERROR;
    }
    bool changed = colorbar->anchor != anchor;
    if (!_colorbar_anchor_matches_orientation(colorbar->orientation, anchor))
    {
        if (colorbar->title_direction == DVZ_COLORBAR_TITLE_DIRECTION_REVERSE)
            return DVZ_ERROR;
        colorbar->orientation =
            anchor == DVZ_SCENE_ANCHOR_PANEL_TOP || anchor == DVZ_SCENE_ANCHOR_PANEL_BOTTOM ?
                DVZ_COLORBAR_ORIENTATION_HORIZONTAL :
                DVZ_COLORBAR_ORIENTATION_VERTICAL;
        colorbar->reserve_px = _colorbar_default_reserve_px(colorbar->orientation);
        changed = true;
    }
    if (!changed)
        return DVZ_OK;
    colorbar->anchor = anchor;
    _colorbar_apply_auto_reserve(colorbar);
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}


/**
 * Update colorbar layout and placement parameters.
 *
 * @param colorbar the colorbar
 * @param desc layout descriptor
 * @return DVZ_OK when the layout was accepted, DVZ_ERROR on error
 */
DvzResult dvz_colorbar_set_layout(DvzColorbar* colorbar, const DvzColorbarDesc* desc)
{
    ANN(colorbar);
    if (desc == NULL)
        return DVZ_ERROR;
    if (!_colorbar_desc_validate(desc))
        return DVZ_ERROR;
    DvzColorbarPlacementMode placement_mode = desc->placement_mode;
    DvzColorbarOrientation orientation = desc->orientation;
    if (colorbar->title_direction == DVZ_COLORBAR_TITLE_DIRECTION_REVERSE &&
        orientation != DVZ_COLORBAR_ORIENTATION_VERTICAL)
        return DVZ_ERROR;
    DvzSceneAnchor anchor =
        desc->anchor != DVZ_SCENE_ANCHOR_NONE ? desc->anchor : _colorbar_default_anchor(orientation);
    if (placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED && !_colorbar_anchor_supported(anchor))
    {
        log_error("attached colorbar anchor must be a panel edge");
        return DVZ_ERROR;
    }
    if (placement_mode == DVZ_COLORBAR_PLACEMENT_ATTACHED &&
        !_colorbar_anchor_matches_orientation(orientation, anchor))
    {
        log_error("attached colorbar anchor must match its orientation");
        return DVZ_ERROR;
    }

    colorbar->placement_mode = placement_mode;
    colorbar->orientation = orientation;
    colorbar->anchor = anchor;
    colorbar->flags = desc->colorbar_flags;
    colorbar->reserve_px =
        _colorbar_positive_or_default(desc->reserve_px, _colorbar_default_reserve_px(orientation));
    colorbar->ramp_width_px =
        _colorbar_positive_or_default(desc->ramp_width_px, COLORBAR_RAMP_THICKNESS_PX);
    colorbar->edge_offset_px =
        _colorbar_positive_or_default(desc->edge_offset_px, COLORBAR_EDGE_OFFSET_PX);
    colorbar->plot_gap_px =
        _colorbar_positive_or_default(desc->plot_gap_px, COLORBAR_PLOT_GAP_PX);
    colorbar->tick_length_px =
        _colorbar_positive_or_default(desc->tick_length_px, COLORBAR_TICK_LENGTH_PX);
    colorbar->label_gap_px =
        _colorbar_positive_or_default(desc->label_gap_px, COLORBAR_LABEL_GAP_PX);
    colorbar->text_renderer = _scene_adornment_text_renderer(
        desc->text_renderer != 0 ? desc->text_renderer : DVZ_TEXT_RENDERER_MSDF_ATLAS);
    colorbar->placement = desc->placement;
    if (desc->title != NULL)
        dvz_strlcpy(colorbar->title, desc->title, sizeof(colorbar->title));

    _colorbar_apply_auto_reserve(colorbar);
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}


/**
 * Set explicit tick positions and optional labels for one colorbar.
 *
 * @param colorbar the colorbar
 * @param ticks explicit tick descriptor
 * @return DVZ_OK when the explicit ticks were stored, DVZ_ERROR on error
 */
DvzResult dvz_colorbar_set_ticks(DvzColorbar* colorbar, const DvzColorbarTicks* ticks)
{
    if (colorbar == NULL || colorbar->rows != NULL || !_colorbar_ticks_validate(ticks))
        return DVZ_ERROR;

    colorbar->explicit_ticks_enabled = true;
    colorbar->explicit_tick_labels_set = ticks->labels != NULL;
    colorbar->explicit_tick_count = ticks->count;
    for (uint32_t i = 0; i < ticks->count; i++)
    {
        colorbar->explicit_ticks[i] = ticks->values[i];
        colorbar->explicit_tick_labels[i][0] = '\0';
        if (ticks->labels != NULL)
        {
            dvz_strlcpy(
                colorbar->explicit_tick_labels[i], ticks->labels[i],
                sizeof(colorbar->explicit_tick_labels[i]));
        }
    }
    for (uint32_t i = ticks->count; i < DVZ_SCENE_MAX_COLORBAR_TICKS; i++)
    {
        colorbar->explicit_ticks[i] = 0.0;
        colorbar->explicit_tick_labels[i][0] = '\0';
    }
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}


/**
 * Clear explicit tick positions and labels for one colorbar.
 *
 * @param colorbar the colorbar
 * @return DVZ_OK when the colorbar was updated, DVZ_ERROR on error
 */
DvzResult dvz_colorbar_clear_ticks(DvzColorbar* colorbar)
{
    if (colorbar == NULL || colorbar->rows != NULL)
        return DVZ_ERROR;
    colorbar->explicit_ticks_enabled = false;
    colorbar->explicit_tick_labels_set = false;
    colorbar->explicit_tick_count = 0;
    for (uint32_t i = 0; i < DVZ_SCENE_MAX_COLORBAR_TICKS; i++)
    {
        colorbar->explicit_ticks[i] = 0.0;
        colorbar->explicit_tick_labels[i][0] = '\0';
    }
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}



/**
 * Set the colorbar title.
 *
 * @param colorbar the colorbar
 * @param title the title, or NULL to clear
 */
DvzResult dvz_colorbar_set_title_markup(DvzColorbar* colorbar, DvzTextMarkup markup)
{
    ANN(colorbar);
    if ((uint32_t)markup > DVZ_TEXT_MARKUP_MATHTEXT)
    {
        log_error("unknown colorbar title markup %u", (uint32_t)markup);
        return DVZ_ERROR;
    }
    if (colorbar->title_markup == (uint32_t)markup)
        return DVZ_OK;
    colorbar->title_markup = (uint32_t)markup;
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}



/**
 * Set the physical along-span position of one colorbar title.
 *
 * @param colorbar the colorbar
 * @param position the requested position
 * @return DVZ_OK on success, DVZ_ERROR for invalid arguments
 */
DvzResult dvz_colorbar_set_title_position(DvzColorbar* colorbar, DvzGuideLabelPosition position)
{
    if (colorbar == NULL || (uint32_t)position > DVZ_GUIDE_LABEL_POSITION_END)
        return DVZ_ERROR;
    if (colorbar->title_position == position)
        return DVZ_OK;
    colorbar->title_position = position;
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}



/**
 * Read the physical along-span position of one colorbar title.
 *
 * @param colorbar the colorbar
 * @param out_position output position
 * @return DVZ_OK on success, DVZ_ERROR for null arguments
 */
DvzResult
dvz_colorbar_get_title_position(const DvzColorbar* colorbar, DvzGuideLabelPosition* out_position)
{
    if (colorbar == NULL || out_position == NULL)
        return DVZ_ERROR;
    *out_position = colorbar->title_position;
    return DVZ_OK;
}



/**
 * Set the reading direction while retaining the physical title position.
 *
 * Forward reads left-to-right or bottom-to-top. Reverse reads top-to-bottom on vertical bars.
 * Changing a reversed bar to horizontal requires restoring forward direction first.
 *
 * @param colorbar the attached or detached colorbar
 * @param direction the title direction
 * @return DVZ_OK on success, DVZ_ERROR for invalid arguments or orientation
 */
DvzResult
dvz_colorbar_set_title_direction(DvzColorbar* colorbar, DvzColorbarTitleDirection direction)
{
    if (colorbar == NULL || (uint32_t)direction > DVZ_COLORBAR_TITLE_DIRECTION_REVERSE ||
        (direction == DVZ_COLORBAR_TITLE_DIRECTION_REVERSE && !_colorbar_vertical(colorbar)))
        return DVZ_ERROR;
    if (colorbar->title_direction == direction)
        return DVZ_OK;
    colorbar->title_direction = direction;
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}



/**
 * Read the direction of a colorbar title.
 *
 * @param colorbar the attached or detached colorbar
 * @param out_direction output direction
 * @return DVZ_OK on success, DVZ_ERROR for null arguments
 */
DvzResult dvz_colorbar_get_title_direction(
    const DvzColorbar* colorbar, DvzColorbarTitleDirection* out_direction)
{
    if (colorbar == NULL || out_direction == NULL)
        return DVZ_ERROR;
    *out_direction = colorbar->title_direction;
    return DVZ_OK;
}



DvzResult dvz_colorbar_set_title(DvzColorbar* colorbar, const char* title)
{
    ANN(colorbar);
    const char* src = title != NULL ? title : "";
    if (strcmp(colorbar->title, src) == 0)
        return DVZ_OK;
    dvz_strlcpy(colorbar->title, src, sizeof(colorbar->title));
    _scene_mark_colorbar_dirty(colorbar);
    return DVZ_OK;
}


/**
 * Rebuild all retained colorbar visuals before FramePlan emission.
 *
 * @param figure the figure
 * @param report optional diagnostic report
 */
void _scene_prepare_colorbar_visuals(DvzFigure* figure, DvzDiagnosticReport* report)
{
    if (figure == NULL || figure->scene == NULL)
        return;
    DvzScene* scene = figure->scene;
    for (uint32_t i = 0; i < scene->colorbar_count; i++)
    {
        DvzColorbar* colorbar = &scene->colorbars[i];
        if (colorbar->scene != scene || colorbar->panel == NULL ||
            colorbar->panel->figure != figure)
            continue;
        _colorbar_apply_auto_reserve(colorbar);
        if (_colorbar_needs_visual_update(colorbar))
            _colorbar_update_visuals(colorbar, report);
    }
}
