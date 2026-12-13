/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <string.h>

#include "_alloc.h"
#include "_compat.h"
#include "_scene.h"
#include "core/panel_layout_internal.h"
#include "core/scene_notify_internal.h"
#include "datoviz/ffi.h"
#include "datoviz/scene.h"
#include "axis_internal.h"
#include "polar_axes_internal.h"
#include "text_internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Validate a title string without truncating it.
 *
 * Line feeds separate title lines; carriage returns are refused so that line breaks have one
 * unambiguous encoding.
 *
 * @param text candidate string, or NULL for empty
 * @return whether the string fits the title contract
 */
static bool _title_text_valid(const char* text)
{
    return text == NULL || (strlen(text) < DVZ_SCENE_LABEL_SIZE && strchr(text, '\r') == NULL);
}



/**
 * Count the lines of a title string.
 *
 * @param text title string, or NULL
 * @return line count, or 0 for an empty title
 */
static uint32_t _title_line_count(const char* text)
{
    if (text == NULL || text[0] == '\0')
        return 0;
    uint32_t lines = 1;
    for (const char* c = text; *c != '\0'; c++)
        lines += *c == '\n' ? 1u : 0u;
    return lines;
}



/**
 * Return whether a title is still the active retained title of its panel.
 *
 * @param title title handle
 * @return whether the title is active
 */
static bool _title_active(const DvzPanelTitle* title)
{
    return title != NULL && title->scene != NULL && title->panel != NULL &&
           title->kind == DVZ_ANNOTATION_PANEL_TITLE &&
           title->title_slot < DVZ_PANEL_TITLE_SLOT_COUNT &&
           title->panel->titles[title->title_slot] == title;
}



/**
 * Resolve the title slot selected by alignment flags.
 *
 * @param title_flags DvzPanelTitleFlags bits
 * @param out_slot output slot: 0 centred, 1 left, 2 right
 * @return whether the flags are known and not contradictory
 */
static bool _title_slot_from_flags(uint32_t title_flags, uint32_t* out_slot)
{
    const uint32_t known = (uint32_t)DVZ_PANEL_TITLE_HIDDEN |
                           (uint32_t)DVZ_PANEL_TITLE_ALIGN_LEFT |
                           (uint32_t)DVZ_PANEL_TITLE_ALIGN_RIGHT;
    bool left = (title_flags & DVZ_PANEL_TITLE_ALIGN_LEFT) != 0;
    bool right = (title_flags & DVZ_PANEL_TITLE_ALIGN_RIGHT) != 0;
    if ((title_flags & ~known) != 0 || (left && right))
        return false;
    *out_slot = left ? DVZ_PANEL_TITLE_SLOT_LEFT :
                right ? DVZ_PANEL_TITLE_SLOT_RIGHT : DVZ_PANEL_TITLE_SLOT_CENTER;
    return true;
}



/**
 * Measure a title at the drawing scale. Return the final line box in logical pixels
 * and, when requested, the widest line advance in the same units.
 *
 * @param panel owning panel
 * @param style title style
 * @param text nonempty title
 * @param size_px logical font size
 * @param width_px optional output width
 * @return line box, or zero to keep the historical line spacing
 */
static float _title_measure(
    const DvzPanel* panel, const DvzTextStyle* style, const char* text, float size_px,
    float* width_px)
{
    const float scale = _scene_screen_scale(panel->figure);
    DvzTextStyle measured = *style;
    measured.size_px = size_px * scale;
    DvzScene* scene = panel->figure->scene;
    DvzTextAtlasBackend backend =
        _text_renderer_backend(style->renderer, &measured, scene->font_defaults.text_size_px);
    // Bitmap realization counts cells. dvz_text_measure would substitute a vector font.
    if (backend == DVZ_TEXT_ATLAS_BACKEND_BUILTIN_BITMAP &&
        !_text_markup_is_formula(text, style->markup))
    {
        if (width_px != NULL)
        {
            uint32_t cols = 0, lines = 0, visible = 0;
            _text_measure_cells(text, &cols, &lines, &visible);
            *width_px = (float)cols * DVZ_TEXT_BITMAP_GLYPH_WIDTH *
                        _text_bitmap_layout_scale(&measured) / scale;
        }
        return 0.0f;
    }
    DvzTextExtent extent = {DVZ_STRUCT_INIT_FIELDS(DvzTextExtent)};
    if (dvz_text_measure(scene, &measured, text, &extent) != DVZ_OK)
        return 0.0f;
    if (width_px != NULL)
        *width_px = extent.width_px / scale;
    return (extent.box_ascent_px + extent.box_descent_px) / scale;
}



/**
 * Return the centred title's widest line, including hidden titles which keep their reserve.
 *
 * @param panel panel with a figure
 * @return width in unscaled logical pixels
 */
float _scene_panel_center_title_width(const DvzPanel* panel)
{
    const DvzPanelTitle* title = panel->titles[DVZ_PANEL_TITLE_SLOT_CENTER];
    if (!_title_active(title) || title->text[0] == '\0')
        return 0.0f;
    const float size =
        _text_style_size_px(&title->style, panel->figure->scene->font_defaults.text_size_px);
    float width = 0.0f;
    (void)_title_measure(panel, &title->style, title->text, size, &width);
    return width;
}



/**
 * Resolve a title's top reserve from its line count, font size and gaps.
 *
 * The final line includes the measured font box (or a taller formula box). Earlier lines add
 * DVZ_PANEL_TITLE_LINE_SPACING times the font size, matching realization. Keep the historical
 * per-line allocation as a lower bound.
 *
 * @param panel owning panel, used to measure formula titles (may be NULL)
 * @param style text style
 * @param text title string, or NULL
 * @param reserve_px explicit reserve lower bound
 * @param gap_px logical-pixel gap above and below text
 * @return required logical-pixel reserve, or 0 for an empty title
 */
static float _title_reserve(
    const DvzPanel* panel, const DvzTextStyle* style, const char* text, float reserve_px,
    float gap_px)
{
    uint32_t lines = _title_line_count(text);
    if (lines == 0)
        return 0.0f;
    const float fallback = panel != NULL && panel->figure != NULL
                               ? panel->figure->scene->font_defaults.text_size_px
                               : 18.0f;
    float size_px = _text_style_size_px(style, fallback);
    float text_px = DVZ_PANEL_TITLE_LINE_SPACING * size_px * (float)lines;
    if (panel != NULL && panel->figure != NULL && style != NULL)
    {
        float box = _title_measure(panel, style, text, size_px, NULL);
        text_px =
            fmaxf(text_px, box + (float)(lines - 1u) * DVZ_PANEL_TITLE_LINE_SPACING * size_px);
    }
    return fmaxf(reserve_px, text_px + 2.0f * gap_px);
}



/**
 * Return the shared title reserve: the maximum over the panel's nonempty titles.
 *
 * @param panel owning panel
 * @param skip title excluded from the maximum, or NULL
 * @return shared top reserve in logical pixels
 */
static float _title_slots_reserve(const DvzPanel* panel, const DvzPanelTitle* skip)
{
    float reserve = 0.0f;
    for (uint32_t i = 0; i < DVZ_PANEL_TITLE_SLOT_COUNT; i++)
    {
        const DvzPanelTitle* title = panel->titles[i];
        if (title == NULL || title == skip || !_title_active(title) || title->text[0] == '\0')
            continue;
        reserve = fmaxf(
            reserve,
            _title_reserve(
                panel, &title->style, title->text, title->title_reserve_px,
                title->title_gap_px));
    }
    return reserve;
}



/**
 * Validate the complete reserve with a candidate title contribution.
 *
 * In an aligned grid the grid sizes each cell from its row and column bands and scales the bands
 * down when they leave too little plot (DVZ_PANEL_LAYOUT_BAND_COMPRESSED), as it does for axis
 * guides. The per-panel sum of the other guide reserves against the current cell is not the
 * layout such a panel uses, so there the title only has to fit beside the manual reserve.
 *
 * @param panel owning panel
 * @param skip title whose current contribution is replaced by the candidate, or NULL
 * @param title_px candidate title contribution
 * @return whether the panel retains a nonempty plot
 */
static bool _title_reserve_valid(const DvzPanel* panel, const DvzPanelTitle* skip, float title_px)
{
    title_px = fmaxf(title_px, _title_slots_reserve(panel, skip));
    DvzPanelReserve total = panel->base_reserve;
    if (_scene_panel_is_aligned(panel))
    {
        total.top_px += title_px;
        return _panel_reserve_valid(panel, &total) ||
               _scene_grid_reserve_fits(panel, title_px, &panel->min_reserve);
    }
    total.left_px += panel->axis_reserve.left_px + panel->colorbar_reserve.left_px +
                     panel->legend_reserve.left_px;
    total.right_px += panel->axis_reserve.right_px + panel->colorbar_reserve.right_px +
                      panel->legend_reserve.right_px;
    total.top_px += panel->axis_reserve.top_px + panel->colorbar_reserve.top_px +
                    panel->legend_reserve.top_px + title_px;
    total.bottom_px += panel->axis_reserve.bottom_px + panel->colorbar_reserve.bottom_px +
                       panel->legend_reserve.bottom_px;
    return _panel_reserve_valid(panel, &total);
}



/**
 * Validate title-specific sizing before a generic annotation style mutation.
 *
 * @param title title annotation
 * @param style candidate text style
 * @return whether the style leaves a nonempty plot
 */
bool _scene_panel_title_style_valid(const DvzAnnotation* title, const DvzTextStyle* style)
{
    return _title_active(title) &&
           _title_reserve_valid(
               title->panel, title,
               _title_reserve(
                   title->panel, style, title->text, title->title_reserve_px,
                   title->title_gap_px));
}



/**
 * Return the title's anchor offsets from its panel anchor, in figure logical pixels.
 *
 * Centred titles are centred on the plot; left and right titles follow the plot's left or right
 * edge. The title's bottom sits the user-scaled gap above the plot top, or above what draws
 * between the title and the plot: a top axis guide, an attached top colorbar or legend, or the
 * top band of the polar axes (angle labels and spine above the plot box). This holds whatever
 * lies in the rest of the top band: an aligned row band, a fixed plot aspect or axis end-label
 * overhang.
 *
 * When the panel is too small for its scaled reserve, the reserve collapses and the plot fills the
 * panel. The title then keeps its own slot from the top of the inner rect, and its bottom never
 * passes the inner bottom, so it stays drawn inside its panel.
 *
 * @param title active title
 * @param out_x output horizontal offset from the panel anchor
 * @param out_y output vertical offset of the title bottom from the panel top
 */
void _scene_panel_title_anchor_offset(const DvzAnnotation* title, double* out_x, double* out_y)
{
    ANN(title);
    ANN(out_x);
    ANN(out_y);
    const DvzPanel* panel = title->panel;
    ANN(panel);
    float px = 0.0f, py = 0.0f, pw = 0.0f, ph = 0.0f;
    float qx = 0.0f, qy = 0.0f, qw = 0.0f, qh = 0.0f;
    _scene_panel_pixel_rect(panel, &px, &py, &pw, &ph);
    _scene_panel_plot_pixel_rect(panel, &qx, &qy, &qw, &qh);
    double offset = (double)((qx + 0.5f * qw) - (px + 0.5f * pw));
    if (title->title_slot == DVZ_PANEL_TITLE_SLOT_LEFT)
        offset = (double)(qx - px);
    else if (title->title_slot == DVZ_PANEL_TITLE_SLOT_RIGHT)
        offset = (double)((qx + qw) - (px + pw));
    // Reserves are logical pixels before the user scale; anchors are figure pixels.
    float scale = _scene_scale_or_one(panel->figure != NULL ? panel->figure->user_scale : 1.0f);
    float between = panel->colorbar_reserve.top_px + panel->legend_reserve.top_px;
    // A top axis guide (tick_top, twin or secondary X) sits between the plot and the title.
    between += _axis_side_band_px(_scene_panel_axis_on_side(panel, DVZ_AXIS_SIDE_TOP));
    // Polar axes reserve the measured top overflow of their navigation-free labels and spine
    // above the plot box, so a title above that band clears the top angle label.
    DvzPanelReserve polar = {0};
    if (_scene_panel_polar_reserve_add(panel, &polar))
        between += polar.top_px;
    float bottom = (qy - py) - (between + title->title_gap_px) * scale;
    // A valid reserve puts the plot at least the title band below the inner top, so these bounds
    // only act once the scaled reserve no longer fits.
    float ix = 0.0f, iy = 0.0f, iw = 0.0f, ih = 0.0f;
    _scene_panel_inner_pixel_rect(panel, &ix, &iy, &iw, &ih);
    float slot = (iy - py) + (_title_slots_reserve(panel, NULL) - title->title_gap_px) * scale;
    bottom = fminf(fmaxf(bottom, slot), (iy - py) + ih);
    *out_x = offset;
    *out_y = (double)bottom;
}



/**
 * Return whether a panel only carries titles: a title strip with no plot content.
 *
 * Plot content is anything that gives the plot rectangle a meaning: an enabled axis, a 2D or 3D
 * view or controller, a colorbar, legend or pinned readout, or an attached visual other than the
 * panel's generated decorations and its own title glyphs. An axis-off data panel keeps its data
 * visuals, so it is not a title strip.
 *
 * @param panel the panel
 * @return whether the panel has a nonempty title and no plot content
 */
bool _scene_panel_title_only(const DvzPanel* panel)
{
    if (panel == NULL || _title_slots_reserve(panel, NULL) <= 0.0f)
        return false;
    for (uint32_t dim = 0; dim < 2; dim++)
    {
        if (panel->axes[dim].panel == panel && panel->axes[dim].enabled)
            return false;
        if (panel->extra_axes[dim] != NULL && panel->extra_axes[dim]->enabled)
            return false;
    }
    if (panel->view2d_enabled || panel->active_view_kind != DVZ_PANEL_VIEW_KIND_NONE ||
        panel->panzoom != NULL || panel->arcball != NULL || panel->camera != NULL ||
        panel->fly != NULL || panel->turntable != NULL || panel->colorbar_count > 0 ||
        panel->legend_count > 0 || panel->pinned_readout_count > 0)
    {
        return false;
    }
    for (uint32_t i = 0; i < panel->visual_count; i++)
    {
        const DvzPanelAttach* attach = &panel->visuals[i];
        if (attach->has_generated_role && attach->generated_role != DVZ_GENERATED_VISUAL_DATA_DEFAULT)
            continue;
        bool title_glyphs = false;
        for (uint32_t s = 0; s < DVZ_PANEL_TITLE_SLOT_COUNT; s++)
        {
            const DvzPanelTitle* title = panel->titles[s];
            title_glyphs = title_glyphs || (title != NULL && attach->visual == title->visual);
        }
        if (!title_glyphs)
            return false;
    }
    return true;
}



/**
 * Track the plot rectangle for a title before realization.
 *
 * Invalidates the realized text only when the anchor offsets moved.
 *
 * @param title title annotation in any slot
 */
void _scene_panel_title_resolve_anchor(DvzAnnotation* title)
{
    if (!_title_active(title))
        return;
    double offset = 0.0, offset_y = 0.0;
    _scene_panel_title_anchor_offset(title, &offset, &offset_y);
    if (!isfinite(offset) || !isfinite(offset_y) ||
        (fabs(title->placement.position[0] - offset) <= 1e-4 &&
         fabs(title->placement.position[1] - offset_y) <= 1e-4))
        return;
    title->placement.position[0] = offset;
    title->placement.position[1] = offset_y;
    title->version = title->version == UINT64_MAX ? 1 : title->version + 1;
    title->dirty_flags |= DVZ_TEXT_DIRTY_PLACEMENT | DVZ_TEXT_DIRTY_LAYOUT | DVZ_TEXT_DIRTY_RENDER;
}



/**
 * Refresh only the title's dedicated top reserve bucket.
 *
 * @param panel owning panel
 */
void _scene_panel_refresh_title_reserve(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    DvzPanelReserve reserve = {0};
    reserve.top_px = _title_slots_reserve(panel, NULL);
    _scene_panel_set_title_reserve(panel, &reserve);
    if (panel->colorbar_count > 0)
        _scene_panel_refresh_colorbar_reserve(panel);
}



/**
 * Invalidate title pixels and guide snapshots after a successful mutation.
 *
 * @param title active title
 */
static void _title_changed(DvzPanelTitle* title)
{
    title->version = title->version == UINT64_MAX ? 1 : title->version + 1;
    title->dirty_flags = DVZ_TEXT_DIRTY_ALL;
    if (title->visual != NULL)
        dvz_visual_set_visible(title->visual, title->title_visible && title->text[0] != '\0');
    _scene_panel_refresh_title_reserve(title->panel);
    _panel_mark_layout_changed(title->panel);
    _scene_notify_request_frame(title->panel->figure);
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the default title descriptor.
 *
 * @return descriptor with automatic sizing and a six-pixel gap
 */
DvzPanelTitleDesc dvz_panel_title_desc(void)
{
    return (DvzPanelTitleDesc){DVZ_STRUCT_INIT_FIELDS(DvzPanelTitleDesc), .gap_px = 6.0f};
}



/**
 * Initialize a title descriptor through its pointer ABI.
 *
 * @param out descriptor output
 * @return whether the output pointer was valid
 */
bool dvz_ffi_panel_title_desc(DvzPanelTitleDesc* out)
{
    if (out == NULL)
        return false;
    *out = dvz_panel_title_desc();
    return true;
}



/**
 * Create one retained panel title (one per alignment slot) using the annotation lifecycle.
 *
 * @param panel owning panel
 * @param desc descriptor, or NULL for defaults
 * @return title, or NULL for invalid input or an occupied alignment slot
 */
DvzPanelTitle* dvz_panel_title(DvzPanel* panel, const DvzPanelTitleDesc* desc)
{
    if (panel == NULL || panel->figure == NULL || panel->figure->scene == NULL)
        return NULL;
    DvzPanelTitleDesc resolved = desc != NULL ? *desc : dvz_panel_title_desc();
    uint32_t slot = DVZ_PANEL_TITLE_SLOT_CENTER;
    if (!DVZ_STRUCT_VALID(&resolved, DvzPanelTitleDesc, 0u) ||
        !_title_slot_from_flags(resolved.title_flags, &slot) || panel->titles[slot] != NULL ||
        !_title_text_valid(resolved.text) || !isfinite(resolved.reserve_px) ||
        resolved.reserve_px < 0.0f || !isfinite(resolved.gap_px) || resolved.gap_px < 0.0f)
        return NULL;
    DvzTextStyle style = dvz_text_style();
    style.size_px = 18.0f;
    float required =
        _title_reserve(panel, &style, resolved.text, resolved.reserve_px, resolved.gap_px);
    if (!_title_reserve_valid(panel, NULL, required))
        return NULL;
    DvzAnnotationDesc annotation_desc = dvz_annotation_desc();
    annotation_desc.text = resolved.text;
    DvzPanelTitle* title = dvz_annotation(panel, &annotation_desc);
    if (title == NULL)
        return NULL;
    title->kind = DVZ_ANNOTATION_PANEL_TITLE;
    title->style = style;
    title->title_reserve_px = resolved.reserve_px;
    title->title_gap_px = resolved.gap_px;
    title->title_visible = (resolved.title_flags & DVZ_PANEL_TITLE_HIDDEN) == 0;
    title->title_slot = slot;
    title->placement = dvz_text_placement();
    // Titles follow the plot: centred on it or on its left or right edge, bottom just above it.
    // The offsets are resolved from the current plot rectangle before each realization.
    title->placement.anchor = slot == DVZ_PANEL_TITLE_SLOT_LEFT ? DVZ_SCENE_ANCHOR_PANEL_TOP_LEFT :
                              slot == DVZ_PANEL_TITLE_SLOT_RIGHT ?
                                                                  DVZ_SCENE_ANCHOR_PANEL_TOP_RIGHT :
                                                                  DVZ_SCENE_ANCHOR_PANEL_TOP;
    title->placement.position[1] = resolved.gap_px;
    title->placement.has_text_anchor = true;
    title->placement.text_anchor[0] = slot == DVZ_PANEL_TITLE_SLOT_LEFT  ? 0.0f :
                                      slot == DVZ_PANEL_TITLE_SLOT_RIGHT ? 1.0f :
                                                                           0.5f;
    title->placement.text_anchor[1] = 1.0f;
    title->placement.depth_test = false;
    panel->titles[slot] = title;
    _title_changed(title);
    return title;
}



/**
 * Return the stable identity of an active title.
 *
 * @param title title handle
 * @return title identity, or DVZ_ID_NONE
 */
DvzId dvz_panel_title_id(const DvzPanelTitle* title)
{
    return _title_active(title) ? title->id : DVZ_ID_NONE;
}



/**
 * Copy a replacement title string before returning.
 *
 * @param title title handle
 * @param text replacement string, or NULL for empty
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DvzResult dvz_panel_title_set_text(DvzPanelTitle* title, const char* text)
{
    if (!_title_active(title) || !_title_text_valid(text))
        return DVZ_ERROR;
    float required =
        _title_reserve(
            title->panel, &title->style, text, title->title_reserve_px, title->title_gap_px);
    if (required > 0.0f && !_title_reserve_valid(title->panel, title, required))
        return DVZ_ERROR;
    dvz_strlcpy(title->text, text != NULL ? text : "", sizeof(title->text));
    _title_changed(title);
    return DVZ_OK;
}



/**
 * Set title text style using the same validation as retained annotations.
 *
 * @param title title handle
 * @param style replacement style, or NULL for title defaults
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DvzResult dvz_panel_title_set_style(DvzPanelTitle* title, const DvzTextStyle* style)
{
    if (!_title_active(title))
        return DVZ_ERROR;
    DvzTextStyle resolved = dvz_text_style();
    if (style == NULL)
        resolved.size_px = 18.0f;
    else if (!_text_style_read(style, &resolved))
        return DVZ_ERROR;
    DvzResult result = dvz_annotation_set_style(title, &resolved);
    if (result == DVZ_OK)
        _panel_mark_layout_changed(title->panel);
    return result;
}



/**
 * Update the title's reserve lower bound and gap without replacing the handle.
 *
 * @param title title handle
 * @param reserve_px reserve lower bound
 * @param gap_px top and bottom gap
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DvzResult dvz_panel_title_set_layout(DvzPanelTitle* title, float reserve_px, float gap_px)
{
    if (!_title_active(title) || !isfinite(reserve_px) || reserve_px < 0.0f || !isfinite(gap_px) ||
        gap_px < 0.0f ||
        !_title_reserve_valid(
            title->panel, title,
            _title_reserve(title->panel, &title->style, title->text, reserve_px, gap_px)))
        return DVZ_ERROR;
    title->title_reserve_px = reserve_px;
    title->title_gap_px = gap_px;
    title->placement.position[1] = gap_px;
    _title_changed(title);
    return DVZ_OK;
}



/**
 * Change visibility while preserving the title reserve to avoid layout jumps.
 *
 * @param title title handle
 * @param visible whether the title is rendered and queryable
 * @return DVZ_OK on success, DVZ_ERROR on invalid input
 */
DvzResult dvz_panel_title_set_visible(DvzPanelTitle* title, bool visible)
{
    if (!_title_active(title))
        return DVZ_ERROR;
    if (title->title_visible != visible)
    {
        title->title_visible = visible;
        _title_changed(title);
    }
    return DVZ_OK;
}



/**
 * Remove title pixels and release only its own reserve contribution.
 *
 * @param title title handle, or NULL
 */
void dvz_panel_title_destroy(DvzPanelTitle* title)
{
    if (_title_active(title))
        dvz_annotation_destroy(title);
}
