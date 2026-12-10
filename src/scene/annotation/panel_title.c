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
#include "text_internal.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Validate a title string without truncating it or introducing multiple lines.
 *
 * @param text candidate string, or NULL for empty
 * @return whether the string fits the single-line title contract
 */
static bool _title_text_valid(const char* text)
{
    return text == NULL || (strlen(text) < DVZ_SCENE_LABEL_SIZE &&
                            strchr(text, '\n') == NULL && strchr(text, '\r') == NULL);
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
 * Resolve a title's top reserve lower bound from its font size and gaps.
 *
 * @param style text style
 * @param reserve_px explicit reserve lower bound
 * @param gap_px logical-pixel gap above and below text
 * @return required logical-pixel reserve
 */
static float _title_reserve(const DvzTextStyle* style, float reserve_px, float gap_px)
{
    return fmaxf(reserve_px, 1.2f * _text_style_size_px(style, 18.0f) + 2.0f * gap_px);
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
            reserve, _title_reserve(&title->style, title->title_reserve_px, title->title_gap_px));
    }
    return reserve;
}



/**
 * Validate the complete reserve with a candidate title contribution.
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
    return _title_active(title) && _title_reserve_valid(
        title->panel, title, title->text[0] != '\0' ?
            _title_reserve(style, title->title_reserve_px, title->title_gap_px) : 0.0f);
}



/**
 * Track the plot edge for a left- or right-aligned title before realization.
 *
 * Updates the horizontal offset from the panel corner anchor and invalidates the realized text
 * only when the plot rectangle moved.
 *
 * @param title title annotation in any slot
 */
void _scene_panel_title_resolve_anchor(DvzAnnotation* title)
{
    if (!_title_active(title) || title->title_slot == DVZ_PANEL_TITLE_SLOT_CENTER)
        return;
    float px = 0.0f, py = 0.0f, pw = 0.0f, ph = 0.0f;
    float qx = 0.0f, qy = 0.0f, qw = 0.0f, qh = 0.0f;
    _scene_panel_pixel_rect(title->panel, &px, &py, &pw, &ph);
    _scene_panel_plot_pixel_rect(title->panel, &qx, &qy, &qw, &qh);
    double offset = title->title_slot == DVZ_PANEL_TITLE_SLOT_LEFT ?
                        (double)(qx - px) :
                        (double)((qx + qw) - (px + pw));
    if (!isfinite(offset) || fabs(title->placement.position[0] - offset) <= 1e-4)
        return;
    title->placement.position[0] = offset;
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
    float required = resolved.text != NULL && resolved.text[0] != '\0' ?
        _title_reserve(&style, resolved.reserve_px, resolved.gap_px) : 0.0f;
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
    // Centred titles stay centred on the panel; aligned titles follow the plot edges, with the
    // horizontal offset resolved from the current plot rectangle before each realization.
    title->placement.anchor = slot == DVZ_PANEL_TITLE_SLOT_LEFT ? DVZ_SCENE_ANCHOR_PANEL_TOP_LEFT :
                              slot == DVZ_PANEL_TITLE_SLOT_RIGHT ?
                                                                  DVZ_SCENE_ANCHOR_PANEL_TOP_RIGHT :
                                                                  DVZ_SCENE_ANCHOR_PANEL_TOP;
    title->placement.position[1] = resolved.gap_px;
    title->placement.has_text_anchor = true;
    title->placement.text_anchor[0] = slot == DVZ_PANEL_TITLE_SLOT_LEFT  ? 0.0f :
                                      slot == DVZ_PANEL_TITLE_SLOT_RIGHT ? 1.0f :
                                                                           0.5f;
    title->placement.text_anchor[1] = 0.0f;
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
    float required = _title_reserve(&title->style, title->title_reserve_px, title->title_gap_px);
    if (text != NULL && text[0] != '\0' && !_title_reserve_valid(title->panel, title, required))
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
    DvzTextStyle resolved = style != NULL ? *style : dvz_text_style();
    if (style == NULL)
        resolved.size_px = 18.0f;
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
    if (!_title_active(title) || !isfinite(reserve_px) || reserve_px < 0.0f ||
        !isfinite(gap_px) || gap_px < 0.0f || !_title_reserve_valid(
            title->panel, title, title->text[0] != '\0' ?
                _title_reserve(&title->style, reserve_px, gap_px) : 0.0f))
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
