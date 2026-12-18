/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene legends                                                                                */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_compat.h"
#include "_log.h"
#include "_scene.h"
#include "core/generated_visual_policy.h"
#include "core/panel_layout_internal.h"
#include "annotation/text_internal.h"
#include "annotation/text_visual_bridge.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"
#include "prepare_internal.h"
#include "scale_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define LEGEND_RESERVE_PX 140.0f
#define LEGEND_EDGE_OFFSET_PX 8.0f
#define LEGEND_PLOT_GAP_PX 12.0f
#define LEGEND_ENTRY_GAP_PX 6.0f
#define LEGEND_MARK_SIZE_PX 12.0f
#define LEGEND_MARK_LABEL_GAP_PX 6.0f
#define LEGEND_TEXT_SIZE_PX 12.0f
#define LEGEND_TITLE_TEXT_SIZE_PX 13.0f
#define LEGEND_LAYOUT_EPS 1e-3f
#define DVZ_LEGEND_DESC_KNOWN_FLAGS 0u



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Validate public legend descriptor ABI fields.
 *
 * @param desc the legend descriptor
 * @return whether the descriptor is accepted
 */
static bool _legend_desc_validate(const DvzLegendDesc* desc)
{
    if (desc == NULL)
        return true;
    if (!DVZ_STRUCT_VALID(desc, DvzLegendDesc, DVZ_LEGEND_DESC_KNOWN_FLAGS))
    {
        log_error("invalid legend descriptor ABI");
        return false;
    }
    return true;
}


/**
 * Return the default legend descriptor.
 *
 * @return default legend descriptor
 */
DvzLegendDesc dvz_legend_desc(void)
{
    return (DvzLegendDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzLegendDesc),
        .placement_mode = DVZ_LEGEND_PLACEMENT_ATTACHED,
        .anchor = DVZ_SCENE_ANCHOR_PANEL_RIGHT,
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
 * Report a legend realization error through logs and optional diagnostics.
 *
 * @param report optional diagnostic report
 * @param message the diagnostic message
 */
static void _legend_report(DvzDiagnosticReport* report, const char* message)
{
    ANN(message);
    log_error("%s", message);
    if (report != NULL)
        (void)dvz_diagnostic_report_add(report, message);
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
static void _legend_pixel_to_visual(
    float width, float height, float x, float y, float z, float out[3])
{
    ANN(out);
    out[0] = width > 0.0f ? 2.0f * x / width - 1.0f : -1.0f;
    out[1] = height > 0.0f ? 1.0f - 2.0f * y / height : 1.0f;
    out[2] = z;
}



/**
 * Mark one retained legend layout as dirty.
 *
 * @param legend the legend
 */
void _scene_mark_legend_dirty(DvzLegend* legend)
{
    if (legend == NULL)
        return;
    legend->dirty = true;
    legend->version = legend->version == UINT64_MAX ? 1 : legend->version + 1;
    _scene_notify_request_frame(legend->panel != NULL ? legend->panel->figure : NULL);
}



/**
 * Return whether a legend anchor is supported by the first slice.
 *
 * @param anchor the anchor
 * @return whether the anchor is a panel edge
 */
static bool _legend_anchor_supported(DvzSceneAnchor anchor)
{
    return anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT || anchor == DVZ_SCENE_ANCHOR_PANEL_RIGHT ||
           anchor == DVZ_SCENE_ANCHOR_PANEL_TOP || anchor == DVZ_SCENE_ANCHOR_PANEL_BOTTOM;
}


/**
 * Return a positive legend descriptor value or its fallback.
 *
 * @param value descriptor value
 * @param fallback default value
 * @return value when positive, otherwise fallback
 */
static float _legend_positive_or_default(float value, float fallback)
{
    return value > 0.0f && isfinite(value) ? value : fallback;
}


static void _legend_measure_formula_content(DvzLegend* legend);


/**
 * Return the reserve one attached legend needs: its configured reserve, grown to its measured
 * formula content plus the edge offset and plot gap.
 *
 * @param legend the legend
 * @return reserve in pixels
 */
static float _legend_reserve_px(DvzLegend* legend)
{
    float reserve_px = _legend_positive_or_default(legend->reserve_px, LEGEND_RESERVE_PX);
    _legend_measure_formula_content(legend);
    bool side = legend->anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT ||
                legend->anchor == DVZ_SCENE_ANCHOR_PANEL_RIGHT;
    float content = side ? legend->formula_content_width_px : legend->formula_content_height_px;
    if (content > 0.0f)
        reserve_px = fmaxf(reserve_px, content + legend->edge_offset_px + legend->plot_gap_px);
    return reserve_px;
}


/**
 * Refresh aggregate attached legend reserve for one panel.
 *
 * @param panel the panel
 */
void _scene_panel_refresh_legend_reserve(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    DvzPanelReserve reserve = {0};
    for (uint32_t i = 0; i < panel->legend_count; i++)
    {
        DvzLegend* legend = panel->legends[i];
        if (legend == NULL || legend->panel != panel)
            continue;
        DvzPanelReserve applied = {0};
        if (legend->placement_mode == DVZ_LEGEND_PLACEMENT_ATTACHED &&
            _legend_anchor_supported(legend->anchor))
        {
            float reserve_px = _legend_reserve_px(legend);
            switch (legend->anchor)
            {
            case DVZ_SCENE_ANCHOR_PANEL_LEFT:
                applied.left_px = reserve_px;
                reserve.left_px += reserve_px;
                break;
            case DVZ_SCENE_ANCHOR_PANEL_RIGHT:
                applied.right_px = reserve_px;
                reserve.right_px += reserve_px;
                break;
            case DVZ_SCENE_ANCHOR_PANEL_TOP:
                applied.top_px = reserve_px;
                reserve.top_px += reserve_px;
                break;
            case DVZ_SCENE_ANCHOR_PANEL_BOTTOM:
                applied.bottom_px = reserve_px;
                reserve.bottom_px += reserve_px;
                break;
            default:
                break;
            }
        }
        legend->auto_reserve = applied;
    }
    _scene_panel_set_legend_reserve(panel, &reserve);
}


/**
 * Apply the deterministic first-slice panel reserve for a legend edge.
 *
 * @param legend the legend
 */
static void _legend_apply_auto_reserve(DvzLegend* legend)
{
    ANN(legend);
    if (legend->panel == NULL)
        return;
    _scene_panel_refresh_legend_reserve(legend->panel);
}



/**
 * Hide all derived visuals owned by a legend.
 *
 * @param legend the legend
 */
static void _legend_hide(DvzLegend* legend)
{
    if (legend == NULL)
        return;
    if (legend->mark_visual != NULL)
        dvz_visual_set_visible(legend->mark_visual, false);
    if (legend->text_visual != NULL)
    {
        dvz_visual_set_visible(legend->text_visual, false);
        _text_visual_hide_glyphs(legend->text_visual);
    }
}


/**
 * Hide one invalid legend and report the validation failure once per dirty cycle.
 *
 * @param legend the legend
 * @param report optional diagnostic report
 * @param message the diagnostic message
 */
static void _legend_fail(DvzLegend* legend, DvzDiagnosticReport* report, const char* message)
{
    ANN(legend);
    ANN(message);
    if (legend->dirty || report != NULL)
        _legend_report(report, message);
    legend->dirty = false;
    _legend_hide(legend);
}


/**
 * Ensure one legend-derived visual is attached to the panel.
 *
 * @param legend the legend
 * @param visual the visual
 * @param role generated visual role
 * @return whether the visual is attached
 */
static bool _legend_attach_visual(DvzLegend* legend, DvzVisual* visual, DvzGeneratedVisualRole role)
{
    ANN(legend);
    ANN(legend->panel);
    ANN(visual);
    return _scene_panel_add_generated_visual(legend->panel, visual, role, 0) == 0;
}


/**
 * Ensure derived mark and text visuals exist for a legend.
 *
 * @param legend the legend
 * @return whether all derived visuals exist
 */
static bool _legend_ensure_visuals(DvzLegend* legend)
{
    ANN(legend);
    if (legend->scene == NULL || legend->panel == NULL)
        return false;
    if (legend->mark_visual == NULL)
    {
        legend->mark_visual = dvz_marker(legend->scene, 0);
        if (legend->mark_visual == NULL)
            return false;
        legend->mark_visual->visible = false;
    }
    if (!_legend_attach_visual(legend, legend->mark_visual, DVZ_GENERATED_VISUAL_LEGEND_MARKS))
        return false;

    if (legend->text_visual == NULL)
    {
        legend->text_visual = _scene_adornment_text_visual(legend->scene, legend->text_renderer);
        if (legend->text_visual == NULL)
            return false;
        legend->text_visual->visible = false;
    }
    return _legend_attach_visual(legend, legend->text_visual, DVZ_GENERATED_VISUAL_LEGEND_TEXT);
}


/**
 * Append one text item to legend text arrays.
 *
 * @param legend the legend
 * @param label text label
 * @param x text position x in panel-local pixels
 * @param y text position y in panel-local pixels
 * @param anchor_x text anchor x
 * @param anchor_y text anchor y
 * @param size text size in pixels
 */
static void _legend_append_text(
    DvzLegend* legend, const char* label, float x, float y, float anchor_x, float anchor_y,
    float size)
{
    ANN(legend);
    ANN(label);
    if (legend->text_count >= DVZ_SCENE_MAX_LEGEND_TEXTS)
        return;
    uint32_t i = legend->text_count++;
    dvz_strlcpy(legend->text_labels[i], label, sizeof(legend->text_labels[i]));
    legend->text_positions[i][0] = x;
    legend->text_positions[i][1] = y;
    legend->text_positions[i][2] = 0.0f;
    legend->text_anchors[i][0] = anchor_x;
    legend->text_anchors[i][1] = anchor_y;
    legend->text_sizes[i] = size;
    legend->text_colors[i][0] = 255;
    legend->text_colors[i][1] = 255;
    legend->text_colors[i][2] = 255;
    legend->text_colors[i][3] = 255;
    legend->text_angles[i] = 0.0f;
    legend->text_markup[i] = DVZ_TEXT_MARKUP_PLAIN;
}


/**
 * Update the legend batched text visual.
 *
 * @param legend the legend
 * @return whether the text update completed without a retryable failure
 */
static bool _legend_update_text(DvzLegend* legend)
{
    ANN(legend);
    if (legend->text_visual == NULL || legend->text_count == 0)
    {
        if (legend->text_visual != NULL)
            dvz_visual_set_visible(legend->text_visual, false);
        return true;
    }
    if (_scene_adornment_text_visual_set_renderer(legend->text_visual, legend->text_renderer) != 0)
    {
        dvz_visual_set_visible(legend->text_visual, false);
        return false;
    }
    const char** strings = (const char**)dvz_calloc(legend->text_count, sizeof(*strings));
    if (strings == NULL)
    {
        dvz_visual_set_visible(legend->text_visual, false);
        return false;
    }
    for (uint32_t i = 0; i < legend->text_count; i++)
        strings[i] = legend->text_labels[i];
    DvzVisualDataUpdate updates[5] = {
        {.attr_name = "position", .data = legend->text_positions, .item_count = legend->text_count},
        {.attr_name = "anchor", .data = legend->text_anchors, .item_count = legend->text_count},
        {.attr_name = "size", .data = legend->text_sizes, .item_count = legend->text_count},
        {.attr_name = "color", .data = legend->text_colors, .item_count = legend->text_count},
        {.attr_name = "angle", .data = legend->text_angles, .item_count = legend->text_count},
    };
    bool any_markup = false;
    for (uint32_t i = 0; i < legend->text_count; i++)
        any_markup = any_markup || legend->text_markup[i] != DVZ_TEXT_MARKUP_PLAIN;
    bool ok =
        _scene_text_visual_set_markup(
            legend->text_visual, DVZ_TEXT_MARKUP_PLAIN, any_markup ? legend->text_markup : NULL,
            any_markup ? legend->text_count : 0) == 0 &&
        dvz_visual_set_strings(legend->text_visual, "text", strings, legend->text_count) == 0 &&
        dvz_visual_set_data_many(legend->text_visual, updates, 5) == 0;
    if (ok)
    {
        dvz_visual_set_visible(legend->text_visual, true);
    }
    else
    {
        dvz_visual_set_visible(legend->text_visual, false);
    }
    dvz_free(strings);
    return ok;
}


/**
 * Resolve an anchored detached legend rectangle to panel-local pixels.
 *
 * @param legend the legend
 * @param panel_x panel x origin in figure pixels
 * @param panel_y panel y origin in figure pixels
 * @param panel_width panel width in pixels
 * @param panel_height panel height in pixels
 * @param out output rectangle as x0, y0, x1, y1 in panel-local pixels
 */
static void _legend_detached_rect(
    const DvzLegend* legend, float panel_x, float panel_y, float panel_width, float panel_height,
    float out[4])
{
    ANN(legend);
    ANN(out);
    DvzPlacement placement = legend->placement;
    float default_height =
        (legend->scale != NULL ? (float)legend->scale->category_count : 1.0f) *
            (legend->mark_size_px + legend->entry_gap_px) +
        (legend->title[0] != '\0' ? 20.0f : 0.0f);
    float width = _legend_positive_or_default(placement.width_px, legend->reserve_px);
    float height = _legend_positive_or_default(placement.height_px, default_height);
    // Formula entries widen and heighten the rectangle to their measured size.
    width = fmaxf(width, legend->formula_content_width_px);
    height = fmaxf(height, legend->formula_content_height_px);
    placement.width_px = width;
    placement.height_px = height;

    DvzRect panel_rect = {.x = panel_x, .y = panel_y, .width = panel_width, .height = panel_height};
    DvzRect figure_rect = {.x = 0.0f, .y = 0.0f, .width = panel_width, .height = panel_height};
    if (legend->panel != NULL && legend->panel->figure != NULL)
    {
        figure_rect.width =
            legend->panel->figure->width > 0 ? (float)legend->panel->figure->width : panel_width;
        figure_rect.height =
            legend->panel->figure->height > 0 ? (float)legend->panel->figure->height :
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
 * Resolve the legend content rectangle to panel-local pixels.
 *
 * @param legend the legend
 * @param panel_x panel x origin in figure pixels
 * @param panel_y panel y origin in figure pixels
 * @param panel_width panel width in pixels
 * @param panel_height panel height in pixels
 * @param out output content rectangle as x0, y0, x1, y1 in panel-local pixels
 */
static void _legend_content_rect(
    const DvzLegend* legend, float panel_x, float panel_y, float panel_width, float panel_height,
    float out[4])
{
    ANN(legend);
    ANN(out);
    if (legend->placement_mode == DVZ_LEGEND_PLACEMENT_DETACHED)
    {
        _legend_detached_rect(legend, panel_x, panel_y, panel_width, panel_height, out);
        return;
    }

    float plot_x = 0.0f;
    float plot_y = 0.0f;
    float plot_width = 0.0f;
    float plot_height = 0.0f;
    _scene_panel_plot_pixel_rect(legend->panel, &plot_x, &plot_y, &plot_width, &plot_height);
    plot_x -= panel_x;
    plot_y -= panel_y;

    if (legend->anchor == DVZ_SCENE_ANCHOR_PANEL_LEFT)
    {
        out[0] = legend->edge_offset_px;
        out[2] = plot_x - legend->plot_gap_px;
        out[1] = plot_y + legend->edge_offset_px;
        out[3] = plot_y + plot_height - legend->edge_offset_px;
    }
    else if (legend->anchor == DVZ_SCENE_ANCHOR_PANEL_RIGHT)
    {
        out[0] = plot_x + plot_width + legend->plot_gap_px;
        out[2] = panel_width - legend->edge_offset_px;
        out[1] = plot_y + legend->edge_offset_px;
        out[3] = plot_y + plot_height - legend->edge_offset_px;
    }
    else if (legend->anchor == DVZ_SCENE_ANCHOR_PANEL_TOP)
    {
        out[0] = plot_x + legend->edge_offset_px;
        out[2] = plot_x + plot_width - legend->edge_offset_px;
        out[1] = legend->edge_offset_px;
        out[3] = plot_y - legend->plot_gap_px;
    }
    else
    {
        out[0] = plot_x + legend->edge_offset_px;
        out[2] = plot_x + plot_width - legend->edge_offset_px;
        out[1] = plot_y + plot_height + legend->plot_gap_px;
        out[3] = panel_height - legend->edge_offset_px;
    }
}


/**
 * Return sorted category indices for a legend scale.
 *
 * @param scale the categorical scale
 * @param out output index table
 * @return number of indices written
 */
static uint32_t _legend_sorted_category_indices(const DvzScale* scale, uint32_t* out)
{
    ANN(scale);
    ANN(out);
    uint32_t count = scale->category_count;
    for (uint32_t i = 0; i < count; i++)
        out[i] = i;
    for (uint32_t i = 0; i < count; i++)
    {
        for (uint32_t j = i + 1; j < count; j++)
        {
            const DvzScaleCategoryState* a = &scale->categories[out[i]];
            const DvzScaleCategoryState* b = &scale->categories[out[j]];
            if (b->order < a->order)
            {
                uint32_t tmp = out[i];
                out[i] = out[j];
                out[j] = tmp;
            }
        }
    }
    return count;
}


/**
 * Return whether a category id is highlighted in one retained legend.
 *
 * @param legend the legend
 * @param id the category id
 * @return whether the category is highlighted
 */
static bool _legend_category_highlighted(const DvzLegend* legend, DvzCategoryId id)
{
    ANN(legend);
    for (uint32_t i = 0; i < legend->highlight_count; i++)
    {
        if (legend->highlighted_ids[i] == id)
            return true;
    }
    return false;
}


/**
 * Rebuild the derived visuals for one retained legend.
 *
 * @param legend the legend
 * @param report optional diagnostic report
 */
/**
 * Measure a formula legend string (label or title) at one text size.
 *
 * Plain rows keep the fixed marker step and the configured reserve; formula rows, titles and
 * reserves grow to the measured formula box.
 *
 * @param legend the legend
 * @param string the label or title
 * @param markup the item markup
 * @param size_px the text size
 * @param out_width formula width in pixels (0 for plain text or a refused formula)
 * @param out_height formula box height in pixels (0 for plain text or a refused formula)
 * @return whether the string is a measured formula
 */
static bool _legend_formula_size(
    DvzLegend* legend, const char* string, uint32_t markup, float size_px, float* out_width,
    float* out_height)
{
    ANN(legend);
    *out_width = 0.0f;
    *out_height = 0.0f;
    if (legend->scene == NULL || !_text_markup_is_formula(string, markup))
        return false;
    // Legend text uses the scene's default font.
    DvzTextFormulaExtent extent = {0};
    const DvzFigure* figure = legend->panel != NULL ? legend->panel->figure : NULL;
    if (!_text_formula_extent(
            legend->scene, NULL, legend->text_renderer, string, size_px * _scene_screen_scale(figure),
            &extent, NULL))
        return false;
    float w = extent.width * size_px;
    float h = (extent.box_ascent + extent.box_descent) * size_px;
    if (!isfinite(w) || !isfinite(h) || w <= 0.0f || h <= 0.0f)
        return false;
    *out_width = w;
    *out_height = h;
    return true;
}



static float _legend_formula_height(
    DvzLegend* legend, const char* string, uint32_t markup, float size_px)
{
    float w = 0.0f, h = 0.0f;
    _legend_formula_size(legend, string, markup, size_px, &w, &h);
    return h;
}



static uint8_t _legend_entry_markup(const DvzLegend* legend, DvzCategoryId id)
{
    uint8_t markup = DVZ_TEXT_MARKUP_PLAIN;
    for (uint32_t k = 0; k < legend->entry_markup_count; k++)
        if (legend->entry_markup_ids[k] == id)
            markup = legend->entry_markup[k];
    return markup;
}



/**
 * Measure the legend content when its title or an entry is a formula: the widest formula row
 * (marker, gap and label, or the title) and the height of all rows, as laid out by
 * _legend_update_visuals(). Both are 0 when every string is plain.
 *
 * @param legend the legend
 */
static void _legend_measure_formula_content(DvzLegend* legend)
{
    ANN(legend);
    legend->formula_content_width_px = 0.0f;
    legend->formula_content_height_px = 0.0f;
    if (legend->scale == NULL)
        return;
    bool any = false;
    float width = 0.0f, height = 0.0f, w = 0.0f, h = 0.0f;
    if (legend->title[0] != '\0')
    {
        if (_legend_formula_size(
                legend, legend->title, legend->title_markup, LEGEND_TITLE_TEXT_SIZE_PX, &w, &h))
        {
            any = true;
            width = w;
        }
        height += fmaxf(24.0f, h + 6.0f);
    }
    for (uint32_t i = 0; i < legend->scale->category_count; i++)
    {
        const DvzScaleCategoryState* category = &legend->scale->categories[i];
        char fallback[32] = {0};
        const char* label = category->has_label ? category->label : fallback;
        if (!category->has_label)
            dvz_snprintf(fallback, sizeof(fallback), "%" PRId64, category->category_id);
        uint8_t markup = _legend_entry_markup(legend, category->category_id);
        if (_legend_formula_size(legend, label, markup, LEGEND_TEXT_SIZE_PX, &w, &h))
        {
            any = true;
            width = fmaxf(width, legend->mark_size_px + legend->mark_label_gap_px + w);
        }
        height += fmaxf(legend->mark_size_px, h) + legend->entry_gap_px;
    }
    if (!any)
        return;
    legend->formula_content_width_px = width;
    legend->formula_content_height_px = height;
}



static void _legend_update_visuals(DvzLegend* legend, DvzDiagnosticReport* report)
{
    ANN(legend);
    if (legend->scene == NULL || legend->panel == NULL || legend->scale == NULL)
        return;
    if (legend->placement_mode == DVZ_LEGEND_PLACEMENT_ATTACHED &&
        !_legend_anchor_supported(legend->anchor))
    {
        _legend_fail(legend, report, "attached legend anchor must be a panel edge");
        return;
    }
    if (legend->scale->kind != DVZ_SCALE_CATEGORICAL)
    {
        _legend_fail(legend, report, "legends require a categorical scale");
        return;
    }
    if (legend->scale->category_count == 0)
    {
        _legend_fail(legend, report, "legend scale has no retained categories");
        return;
    }

    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_rect(legend->panel, &panel_x, &panel_y, &width, &height);
    if (!(width > 0.0f) || !(height > 0.0f) || !isfinite(width) || !isfinite(height))
    {
        legend->realized_panel_width = 0.0f;
        legend->realized_panel_height = 0.0f;
        _legend_hide(legend);
        return;
    }
    legend->realized_panel_width = width;
    legend->realized_panel_height = height;
    // Category labels may have changed on the scale: keep the reserve fitted to formula content.
    if (legend->placement_mode == DVZ_LEGEND_PLACEMENT_ATTACHED)
        _scene_panel_refresh_legend_reserve(legend->panel);
    else
        _legend_measure_formula_content(legend);
    if (!_legend_ensure_visuals(legend))
    {
        _legend_hide(legend);
        return;
    }

    float rect[4] = {0};
    _legend_content_rect(legend, panel_x, panel_y, width, height, rect);
    if (rect[0] < 0.0f || rect[1] < 0.0f || rect[2] > width || rect[3] > height ||
        rect[2] <= rect[0] || rect[3] <= rect[1])
    {
        if (legend->placement_mode == DVZ_LEGEND_PLACEMENT_ATTACHED)
        {
            // A collapsed or resized panel may have no room for its legend band.
            // A later size change will trigger layout again.
            legend->dirty = false;
            _legend_hide(legend);
        }
        else
            _legend_fail(legend, report, "panel is too small for deterministic legend layout");
        return;
    }

    typedef struct LegendWorkspace
    {
        uint32_t sorted[DVZ_SCENE_MAX_SCALE_CATEGORIES];
        float mark_positions[DVZ_SCENE_MAX_SCALE_CATEGORIES][3];
        DvzColor mark_colors[DVZ_SCENE_MAX_SCALE_CATEGORIES];
        float mark_sizes[DVZ_SCENE_MAX_SCALE_CATEGORIES];
        float mark_angles[DVZ_SCENE_MAX_SCALE_CATEGORIES];
        uint32_t mark_shapes[DVZ_SCENE_MAX_SCALE_CATEGORIES];
    } LegendWorkspace;
    LegendWorkspace* workspace = (LegendWorkspace*)dvz_calloc(1, sizeof(*workspace));
    if (workspace == NULL)
    {
        legend->dirty = true;
        _legend_hide(legend);
        return;
    }
    uint32_t count = _legend_sorted_category_indices(legend->scale, workspace->sorted);
    legend->entry_count = count;
    legend->text_count = 0;

    if (legend->title[0] != '\0')
    {
        _legend_append_text(
            legend, legend->title, rect[0], rect[1], 0.0f, 0.0f, LEGEND_TITLE_TEXT_SIZE_PX);
        if (legend->text_count > 0)
            legend->text_markup[legend->text_count - 1] = (uint8_t)legend->title_markup;
    }

    float title_step = 0.0f;
    if (legend->title[0] != '\0')
    {
        float h = _legend_formula_height(
            legend, legend->title, legend->title_markup, LEGEND_TITLE_TEXT_SIZE_PX);
        title_step = fmaxf(24.0f, h + 6.0f);
    }
    float y_top = rect[1] + title_step;
    uint32_t mark_count = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        const DvzScaleCategoryState* category = &legend->scale->categories[workspace->sorted[i]];
        char fallback[32] = {0};
        const char* label = category->has_label ? category->label : fallback;
        if (!category->has_label)
            dvz_snprintf(fallback, sizeof(fallback), "%" PRId64, category->category_id);
        uint8_t entry_markup = _legend_entry_markup(legend, category->category_id);
        // A formula row is as tall as its measured box; plain rows keep the marker step.
        float row = fmaxf(
            legend->mark_size_px,
            _legend_formula_height(legend, label, entry_markup, LEGEND_TEXT_SIZE_PX));
        float y = y_top + 0.5f * row;
        float mark_x = rect[0] + 0.5f * legend->mark_size_px;
        if (y + 0.5f * row > rect[3])
            break;
        _legend_pixel_to_visual(
            width, height, mark_x, y, 0.0f, workspace->mark_positions[mark_count]);
        workspace->mark_colors[mark_count] = category->color;
        workspace->mark_sizes[mark_count] =
            _legend_category_highlighted(legend, category->category_id)
                ? 1.45f * legend->mark_size_px
                : legend->mark_size_px;
        workspace->mark_angles[mark_count] = 0.0f;
        workspace->mark_shapes[mark_count] = DVZ_MARKER_SHAPE_SQUARE;

        uint32_t text_count = legend->text_count;
        _legend_append_text(
            legend, label, rect[0] + legend->mark_size_px + legend->mark_label_gap_px, y, 0.0f,
            0.5f, LEGEND_TEXT_SIZE_PX);
        if (legend->text_count > text_count)
            legend->text_markup[legend->text_count - 1] = entry_markup;
        y_top += row + legend->entry_gap_px;
        mark_count++;
    }

    DvzVisualDataUpdate updates[5] = {
        {.attr_name = "position", .data = workspace->mark_positions, .item_count = mark_count},
        {.attr_name = "color", .data = workspace->mark_colors, .item_count = mark_count},
        {.attr_name = "diameter_px", .data = workspace->mark_sizes, .item_count = mark_count},
        {.attr_name = "angle", .data = workspace->mark_angles, .item_count = mark_count},
        {.attr_name = "shape", .data = workspace->mark_shapes, .item_count = mark_count},
    };
    if (mark_count > 0 && dvz_visual_set_data_many(legend->mark_visual, updates, 5) == 0)
        dvz_visual_set_visible(legend->mark_visual, true);
    else
        dvz_visual_set_visible(legend->mark_visual, false);
    legend->dirty = !_legend_update_text(legend);
    dvz_free(workspace);
}


/**
 * Return whether one retained legend needs its derived visuals rebuilt.
 *
 * @param legend the legend
 * @return whether the legend visual payloads need rebuilding
 */
static bool _legend_needs_visual_update(const DvzLegend* legend)
{
    ANN(legend);
    if (legend->dirty || legend->mark_visual == NULL || legend->text_visual == NULL)
        return true;
    if (legend->panel == NULL)
        return false;

    float panel_x = 0.0f;
    float panel_y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    _scene_panel_pixel_rect(legend->panel, &panel_x, &panel_y, &width, &height);
    (void)panel_x;
    (void)panel_y;
    if (!(width > 0.0f) || !(height > 0.0f) || !isfinite(width) || !isfinite(height))
        return true;
    return fabsf(width - legend->realized_panel_width) > LEGEND_LAYOUT_EPS ||
           fabsf(height - legend->realized_panel_height) > LEGEND_LAYOUT_EPS;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Create a panel-attached legend bound to a categorical scale.
 *
 * @param panel the panel
 * @param scale the categorical scale
 * @param desc the legend descriptor, or NULL for defaults
 * @return the legend, or NULL on allocation failure
 */
DvzLegend* dvz_legend(DvzPanel* panel, DvzScale* scale, const DvzLegendDesc* desc)
{
    ANN(panel);
    ANN(scale);
    if (!_legend_desc_validate(desc))
        return NULL;
    DvzLegendDesc resolved = desc != NULL ? *desc : dvz_legend_desc();
    if (panel->figure == NULL || panel->figure->scene == NULL)
    {
        log_error("cannot create a legend on a detached panel");
        return NULL;
    }
    DvzScene* scene = panel->figure->scene;
    if (scale->scene != scene)
    {
        log_error("cannot attach a scale from a different scene to a panel legend");
        return NULL;
    }
    if (scale->kind != DVZ_SCALE_CATEGORICAL)
    {
        log_error("legends require a categorical scale; use a colorbar for continuous scales");
        return NULL;
    }
    DvzLegendPlacementMode placement_mode = resolved.placement_mode;
    DvzSceneAnchor anchor = resolved.anchor != DVZ_SCENE_ANCHOR_NONE ?
                                resolved.anchor :
                                DVZ_SCENE_ANCHOR_PANEL_RIGHT;
    if (placement_mode == DVZ_LEGEND_PLACEMENT_ATTACHED && !_legend_anchor_supported(anchor))
    {
        log_error("attached legend anchor must be a panel edge");
        return NULL;
    }
    if (scene->legend_count >= DVZ_SCENE_MAX_LEGENDS)
    {
        log_error("maximum legend count reached");
        return NULL;
    }
    if (panel->legend_count >= DVZ_SCENE_MAX_PANEL_LEGENDS)
    {
        log_error("maximum panel legend count reached");
        return NULL;
    }

    DvzLegend* legend = &scene->legends[scene->legend_count++];
    dvz_memset(legend, sizeof(DvzLegend), 0, sizeof(DvzLegend));
    legend->scene = scene;
    legend->id = _scene_next_id(scene);
    legend->panel = panel;
    legend->scale = scale;
    legend->placement_mode = placement_mode;
    legend->anchor = anchor;
    legend->flags = resolved.legend_flags;
    legend->reserve_px = _legend_positive_or_default(resolved.reserve_px, LEGEND_RESERVE_PX);
    legend->edge_offset_px = _legend_positive_or_default(
        resolved.edge_offset_px, LEGEND_EDGE_OFFSET_PX);
    legend->plot_gap_px = _legend_positive_or_default(
        resolved.plot_gap_px, LEGEND_PLOT_GAP_PX);
    legend->entry_gap_px = _legend_positive_or_default(
        resolved.entry_gap_px, LEGEND_ENTRY_GAP_PX);
    legend->mark_size_px = _legend_positive_or_default(
        resolved.mark_size_px, LEGEND_MARK_SIZE_PX);
    legend->mark_label_gap_px = _legend_positive_or_default(
        resolved.mark_label_gap_px, LEGEND_MARK_LABEL_GAP_PX);
    legend->text_renderer = _scene_adornment_text_renderer(
        resolved.text_renderer != 0 ? resolved.text_renderer : DVZ_TEXT_RENDERER_MSDF_ATLAS);
    legend->placement = resolved.placement;
    if (resolved.title != NULL)
        dvz_strlcpy(legend->title, resolved.title, sizeof(legend->title));
    legend->dirty = true;
    legend->version = 1;
    panel->legends[panel->legend_count++] = legend;
    _legend_apply_auto_reserve(legend);
    return legend;
}


DvzId dvz_legend_id(const DvzLegend* legend)
{
    return legend != NULL && legend->scene != NULL ? legend->id : DVZ_ID_NONE;
}


/**
 * Destroy a legend.
 *
 * @param legend the legend
 */
void dvz_legend_destroy(DvzLegend* legend)
{
    if (legend == NULL)
        return;
    _legend_hide(legend);
    DvzPanel* panel = legend->panel;
    if (panel != NULL)
    {
        for (uint32_t i = 0; i < panel->legend_count; i++)
        {
            if (panel->legends[i] != legend)
                continue;
            for (uint32_t j = i + 1; j < panel->legend_count; j++)
                panel->legends[j - 1] = panel->legends[j];
            panel->legends[panel->legend_count - 1] = NULL;
            panel->legend_count--;
            break;
        }
        _scene_panel_refresh_legend_reserve(panel);
    }
    legend->scene = NULL;
    legend->panel = NULL;
    legend->scale = NULL;
    legend->dirty = false;
    legend->mark_visual = NULL;
    legend->text_visual = NULL;
    legend->entry_count = 0;
}


/**
 * Update legend layout and placement parameters.
 *
 * @param legend the legend
 * @param desc layout descriptor
 * @return DVZ_OK when the layout was accepted, DVZ_ERROR on error
 */
DvzResult dvz_legend_set_layout(DvzLegend* legend, const DvzLegendDesc* desc)
{
    ANN(legend);
    if (desc == NULL)
        return DVZ_ERROR;
    if (!_legend_desc_validate(desc))
        return DVZ_ERROR;
    DvzLegendPlacementMode placement_mode = desc->placement_mode;
    DvzSceneAnchor anchor =
        desc->anchor != DVZ_SCENE_ANCHOR_NONE ? desc->anchor : DVZ_SCENE_ANCHOR_PANEL_RIGHT;
    if (placement_mode == DVZ_LEGEND_PLACEMENT_ATTACHED && !_legend_anchor_supported(anchor))
    {
        log_error("attached legend anchor must be a panel edge");
        return DVZ_ERROR;
    }
    legend->placement_mode = placement_mode;
    legend->anchor = anchor;
    legend->flags = desc->legend_flags;
    legend->reserve_px = _legend_positive_or_default(desc->reserve_px, LEGEND_RESERVE_PX);
    legend->edge_offset_px =
        _legend_positive_or_default(desc->edge_offset_px, LEGEND_EDGE_OFFSET_PX);
    legend->plot_gap_px = _legend_positive_or_default(desc->plot_gap_px, LEGEND_PLOT_GAP_PX);
    legend->entry_gap_px = _legend_positive_or_default(desc->entry_gap_px, LEGEND_ENTRY_GAP_PX);
    legend->mark_size_px = _legend_positive_or_default(desc->mark_size_px, LEGEND_MARK_SIZE_PX);
    legend->mark_label_gap_px =
        _legend_positive_or_default(desc->mark_label_gap_px, LEGEND_MARK_LABEL_GAP_PX);
    legend->text_renderer = _scene_adornment_text_renderer(
        desc->text_renderer != 0 ? desc->text_renderer : DVZ_TEXT_RENDERER_MSDF_ATLAS);
    legend->placement = desc->placement;
    if (desc->title != NULL)
        dvz_strlcpy(legend->title, desc->title, sizeof(legend->title));
    _legend_apply_auto_reserve(legend);
    _scene_mark_legend_dirty(legend);
    return DVZ_OK;
}


/**
 * Set the legend title.
 *
 * @param legend the legend
 * @param title the title, or NULL to clear
 */
DvzResult dvz_legend_set_title_markup(DvzLegend* legend, DvzTextMarkup markup)
{
    ANN(legend);
    if ((uint32_t)markup > DVZ_TEXT_MARKUP_MATHTEXT)
    {
        log_error("unknown legend text markup %u", (uint32_t)markup);
        return DVZ_ERROR;
    }
    if (legend->title_markup == (uint32_t)markup)
        return DVZ_OK;
    legend->title_markup = (uint32_t)markup;
    _legend_apply_auto_reserve(legend);
    _scene_mark_legend_dirty(legend);
    return DVZ_OK;
}



DvzResult dvz_legend_set_entry_markup(DvzLegend* legend, DvzCategoryId id, DvzTextMarkup markup)
{
    ANN(legend);
    if ((uint32_t)markup > DVZ_TEXT_MARKUP_MATHTEXT)
    {
        log_error("unknown legend text markup %u", (uint32_t)markup);
        return DVZ_ERROR;
    }
    for (uint32_t i = 0; i < legend->entry_markup_count; i++)
    {
        if (legend->entry_markup_ids[i] != id)
            continue;
        if (legend->entry_markup[i] == (uint8_t)markup)
            return DVZ_OK;
        legend->entry_markup[i] = (uint8_t)markup;
        _legend_apply_auto_reserve(legend);
    _scene_mark_legend_dirty(legend);
        return DVZ_OK;
    }
    if (markup == DVZ_TEXT_MARKUP_PLAIN)
        return DVZ_OK;
    if (legend->entry_markup_count >= DVZ_SCENE_MAX_SCALE_CATEGORIES)
    {
        log_error("too many legend entry markups");
        return DVZ_ERROR;
    }
    legend->entry_markup_ids[legend->entry_markup_count] = id;
    legend->entry_markup[legend->entry_markup_count] = (uint8_t)markup;
    legend->entry_markup_count++;
    _legend_apply_auto_reserve(legend);
    _scene_mark_legend_dirty(legend);
    return DVZ_OK;
}



DvzResult dvz_legend_set_title(DvzLegend* legend, const char* title)
{
    ANN(legend);
    const char* src = title != NULL ? title : "";
    if (strcmp(legend->title, src) == 0)
        return DVZ_OK;
    dvz_strlcpy(legend->title, src, sizeof(legend->title));
    _legend_apply_auto_reserve(legend);
    _scene_mark_legend_dirty(legend);
    return DVZ_OK;
}


/**
 * Highlight one categorical legend entry.
 *
 * @param legend the legend
 * @param id category id to highlight
 * @return DVZ_OK when the highlight state was accepted, DVZ_ERROR on error
 */
DvzResult dvz_legend_set_highlight(DvzLegend* legend, DvzCategoryId id)
{
    return dvz_legend_set_highlights(legend, &id, 1);
}


/**
 * Clear all highlighted categorical legend entries.
 *
 * @param legend the legend
 * @return DVZ_OK when the highlight state was accepted, DVZ_ERROR on error
 */
DvzResult dvz_legend_clear_highlight(DvzLegend* legend)
{
    ANN(legend);
    if (legend->highlight_count == 0)
        return DVZ_OK;
    dvz_memset(
        legend->highlighted_ids, sizeof(legend->highlighted_ids), 0,
        sizeof(legend->highlighted_ids));
    legend->highlight_count = 0;
    _scene_mark_legend_dirty(legend);
    return DVZ_OK;
}


/**
 * Highlight multiple categorical legend entries.
 *
 * @param legend the legend
 * @param ids category ids to highlight
 * @param count number of highlighted category ids
 * @return DVZ_OK when the highlight state was accepted, DVZ_ERROR on error
 */
DvzResult dvz_legend_set_highlights(DvzLegend* legend, const DvzCategoryId* ids, uint32_t count)
{
    ANN(legend);
    if (count > DVZ_SCENE_MAX_SCALE_CATEGORIES)
    {
        log_error("too many legend highlights (%" PRIu32 " > %u)", count,
                  DVZ_SCENE_MAX_SCALE_CATEGORIES);
        return DVZ_ERROR;
    }
    if (count > 0 && ids == NULL)
    {
        log_error("legend highlight ids are required when count is nonzero");
        return DVZ_ERROR;
    }

    if (legend->highlight_count == count)
    {
        bool same = true;
        for (uint32_t i = 0; i < count; i++)
        {
            if (legend->highlighted_ids[i] != ids[i])
            {
                same = false;
                break;
            }
        }
        if (same)
            return DVZ_OK;
    }

    dvz_memset(
        legend->highlighted_ids, sizeof(legend->highlighted_ids), 0,
        sizeof(legend->highlighted_ids));
    if (count > 0)
        dvz_memcpy(
            legend->highlighted_ids, count * sizeof(DvzCategoryId), ids,
            count * sizeof(DvzCategoryId));
    legend->highlight_count = count;
    _scene_mark_legend_dirty(legend);
    return DVZ_OK;
}



/**
 * Rebuild all retained legend visuals before FramePlan emission.
 *
 * @param figure the figure
 * @param report optional diagnostic report
 */
void _scene_prepare_legend_visuals(DvzFigure* figure, DvzDiagnosticReport* report)
{
    if (figure == NULL || figure->scene == NULL)
        return;
    DvzScene* scene = figure->scene;
    for (uint32_t i = 0; i < scene->legend_count; i++)
    {
        DvzLegend* legend = &scene->legends[i];
        if (legend->scene != scene || legend->panel == NULL || legend->panel->figure != figure)
            continue;
        _legend_apply_auto_reserve(legend);
        if (_legend_needs_visual_update(legend))
            _legend_update_visuals(legend, report);
    }
}
